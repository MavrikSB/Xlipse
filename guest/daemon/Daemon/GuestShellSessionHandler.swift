// SPDX-License-Identifier: GPL-3.0-or-later
import Darwin
import Foundation
import IcliKit
import NIOCore
import NIOWebSocket
import VphonedNative

final class GuestSessionLimit: @unchecked Sendable {
    static let interactive = GuestSessionLimit(limit: 8, what: "interactive sessions")
    static let evaluations = GuestSessionLimit(limit: 16, what: "scripts")

    private let lock = NSLock()
    private let limit: Int
    private let what: String
    private var count = 0

    init(limit: Int, what: String) {
        self.limit = limit
        self.what = what
    }

    var refusal: String {
        "This guest is already running \(limit) \(what); end one and try again"
    }

    func acquire() -> Bool {
        lock.lock()
        defer { lock.unlock() }
        guard count < limit else { return false }
        count += 1
        return true
    }

    func release() {
        lock.lock()
        if count > 0 { count -= 1 }
        lock.unlock()
    }
}

final class GuestShellSessionHandler: ChannelInboundHandler, @unchecked Sendable {
    typealias InboundIn = WebSocketFrame
    typealias OutboundOut = WebSocketFrame

    struct Request {
        var program: String
        var columns: Int32
        var rows: Int32
    }

    private final class Delivery: @unchecked Sendable {
        var active = true
    }

    private let request: Request
    private let terminalWrites = DispatchQueue(label: "vphoned.session.terminal", qos: .userInitiated)
    private let lock = NSLock()
    private var master: Int32 = -1
    private var session: pid_t = -1
    private var ended = false
    private var closing = false

    init(request: Request) {
        self.request = request
    }

    static func request(from uri: String) -> Request? {
        let path = uri.split(separator: "?", maxSplits: 1).first.map(String.init) ?? uri
        guard path == "/v1/shell" else { return nil }
        let components = URLComponents(string: "http://vphoned\(uri)")
        var request = Request(program: "repl", columns: 80, rows: 24)
        for item in components?.queryItems ?? [] {
            guard let value = item.value, !value.isEmpty else { continue }
            switch item.name {
            case "program": request.program = value
            case "cols", "columns": request.columns = size(value) ?? request.columns
            case "rows": request.rows = size(value) ?? request.rows
            default: break
            }
        }
        return request
    }

    private static func size(_ value: String) -> Int32? {
        guard let number = Int(value), number > 0 else { return nil }
        return clamped(number)
    }

    private static func clamped(_ size: Int) -> Int32 {
        Int32(min(max(size, 0), 9999))
    }

    static func resolveProgram(_ name: String) throws -> String? {
        if name.isEmpty || name == "repl" || name == "js" { return nil }
        if name.hasPrefix("/") {
            guard access(name, X_OK) == 0 else {
                throw GuestAPIError.invalidRequest("\(name) is not an executable file in this guest", hint: "Pass an absolute path to an executable file, or a program name from the bootstrap")
            }
            return name
        }
        guard !name.contains("/") else {
            throw GuestAPIError.invalidRequest("program must be a name or an absolute path")
        }
        switch GuestBootstrapProgram.lookup(name, jbroot: GuestAPI.jailbreakInfo()["jbroot"] as? String) {
        case let .found(path):
            return path
        case .noBootstrap:
            throw GuestAPIError.invalidRequest(
                "This guest has no bootstrap, so there is no \(name) to run. "
                    + "Leave program unset for vphoned's own session.",
            )
        case let .notFound(root):
            throw GuestAPIError.invalidRequest("The bootstrap at \(root) has no \(name)", hint: "Pass a program that exists in the bootstrap, or leave program unset for vphoned's own session")
        }
    }

    func handlerAdded(context: ChannelHandlerContext) {
        let channel = context.channel
        guard GuestSessionLimit.interactive.acquire() else {
            refuse(GuestSessionLimit.interactive.refusal, on: channel)
            return
        }
        let program: String?
        do {
            program = try Self.resolveProgram(request.program)
        } catch {
            GuestSessionLimit.interactive.release()
            refuse(String(describing: error), on: channel)
            return
        }
        if program == nil, !probeAvailable() {
            GuestSessionLimit.interactive.release()
            refuse("This guest has no JavaScriptCore, so there is no session to open.", on: channel)
            return
        }

        var started: pid_t = -1
        let descriptor: Int32 = if let program {
            program.withCString { vp_session_open($0, request.columns, request.rows, &started) }
        } else {
            vp_session_open(nil, request.columns, request.rows, &started)
        }
        guard descriptor >= 0 else {
            GuestSessionLimit.interactive.release()
            refuse("Could not open a session: \(String(cString: strerror(errno)))", on: channel)
            return
        }
        lock.lock()
        master = descriptor
        session = started
        lock.unlock()

        let reader = Thread { [self] in pump(on: channel, terminal: descriptor) }
        reader.name = "vphoned.session.reader"
        reader.stackSize = 512 * 1024
        reader.start()
    }

    private func pump(on channel: Channel, terminal: Int32) {
        var bytes = [UInt8](repeating: 0, count: 8192)
        while true {
            let count = bytes.withUnsafeMutableBytes { Darwin.read(terminal, $0.baseAddress, $0.count) }
            if count > 0 {
                guard forward(Array(bytes[0 ..< count]), to: channel) else { break }
                continue
            }
            if count < 0, errno == EINTR { continue }
            break
        }
        finish(on: channel)
    }

    private func forward(_ bytes: [UInt8], to channel: Channel) -> Bool {
        let delivered = DispatchSemaphore(value: 0)
        let delivery = Delivery()
        channel.eventLoop.execute {
            guard channel.isActive else {
                delivery.active = false
                delivered.signal()
                return
            }
            var payload = channel.allocator.buffer(capacity: bytes.count)
            payload.writeBytes(bytes)
            channel.writeAndFlush(WebSocketFrame(fin: true, opcode: .binary, data: payload))
                .whenComplete { result in
                    if case .failure = result { delivery.active = false }
                    delivered.signal()
                }
        }
        _ = delivered.wait(timeout: .now() + 30)
        return delivery.active
    }

    private func sendToTerminal(_ buffer: ByteBuffer) {
        var buffer = buffer
        guard let bytes = buffer.readBytes(length: buffer.readableBytes), !bytes.isEmpty else { return }
        terminalWrites.async { [self] in
            lock.lock()
            defer { lock.unlock() }
            guard !ended, master >= 0 else { return }
            var offset = 0
            while offset < bytes.count {
                let sent = bytes.withUnsafeBytes {
                    Darwin.write(master, $0.baseAddress?.advanced(by: offset), bytes.count - offset)
                }
                if sent > 0 {
                    offset += sent
                    continue
                }
                if sent < 0, errno == EINTR { continue }
                break
            }
        }
    }

    private func handle(control text: String) {
        guard let object = try? JSONSerialization.jsonObject(with: Data(text.utf8)) as? [String: Any] else { return }
        if let size = object["resize"] as? [Any], size.count == 2,
           let columns = (size[0] as? NSNumber)?.intValue, let rows = (size[1] as? NSNumber)?.intValue
        {
            lock.lock()
            if !ended, master >= 0 {
                vp_session_resize(master, Self.clamped(columns), Self.clamped(rows))
            }
            lock.unlock()
        }
        if let name = object["signal"] as? String, let number = Self.signals[name.uppercased()] {
            lock.lock()
            if !ended, session > 0 { kill(-session, number) }
            lock.unlock()
        }
    }

    private static let signals: [String: Int32] = [
        "HUP": SIGHUP, "SIGHUP": SIGHUP,
        "INT": SIGINT, "SIGINT": SIGINT,
        "QUIT": SIGQUIT, "SIGQUIT": SIGQUIT,
        "TERM": SIGTERM, "SIGTERM": SIGTERM,
        "KILL": SIGKILL, "SIGKILL": SIGKILL,
    ]

    func channelRead(context: ChannelHandlerContext, data: NIOAny) {
        let frame = unwrapInboundIn(data)
        guard !closing else { return }
        switch frame.opcode {
        case .binary:
            sendToTerminal(frame.unmaskedData)
        case .text:
            var payload = frame.unmaskedData
            if let text = payload.readString(length: payload.readableBytes) {
                handle(control: text)
            }
        case .ping:
            context.writeAndFlush(
                wrapOutboundOut(WebSocketFrame(fin: true, opcode: .pong, data: frame.unmaskedData)),
                promise: nil,
            )
        case .connectionClose:
            closing = true
            let channel = context.channel
            context.writeAndFlush(
                wrapOutboundOut(WebSocketFrame(fin: true, opcode: .connectionClose, data: frame.unmaskedData)),
            ).whenComplete { _ in channel.closeAfterPeer() }
        default:
            close(1003, on: context.channel)
        }
    }

    func channelInactive(context: ChannelHandlerContext) {
        closing = true
        requestEnd()
        context.fireChannelInactive()
    }

    func errorCaught(context: ChannelHandlerContext, error _: Error) {
        context.close(promise: nil)
    }

    private func requestEnd() {
        lock.lock()
        let ending = ended ? -1 : session
        if ending > 0 {
            kill(ending, SIGHUP)
            kill(-ending, SIGHUP)
        }
        lock.unlock()
        guard ending > 0 else { return }
        DispatchQueue.global().asyncAfter(deadline: .now() + 3) { [weak self] in
            guard let self else { return }
            lock.lock()
            defer { lock.unlock() }
            guard !ended, session == ending else { return }
            kill(ending, SIGKILL)
            kill(-ending, SIGKILL)
        }
    }

    private func finish(on channel: Channel) {
        lock.lock()
        if ended {
            lock.unlock()
            return
        }
        ended = true
        let terminal = master
        let ending = session
        master = -1
        session = -1
        lock.unlock()

        let status = vp_session_close(terminal, ending, 2)
        GuestSessionLimit.interactive.release()

        var ended: [String: Any] = ["exit": NSNull()]
        if status >= 0 {
            let signalled = status & 0x7F
            ended = signalled != 0 ? ["signal": signalled] : ["exit": (status >> 8) & 0xFF]
        }
        let data = (try? JSONSerialization.data(withJSONObject: ended, options: [.sortedKeys])) ?? Data()
        send(text: data, on: channel, thenClose: 1000)
    }

    private func refuse(_ message: String, on channel: Channel) {
        let data = (try? JSONSerialization.data(withJSONObject: ["error": message])) ?? Data()
        send(text: data, on: channel, thenClose: 1011)
    }

    private func send(text data: Data, on channel: Channel, thenClose code: UInt16) {
        let write: @Sendable () -> Void = { [self] in
            guard channel.isActive else { return }
            var payload = channel.allocator.buffer(capacity: data.count)
            payload.writeBytes(data)
            channel.writeAndFlush(WebSocketFrame(fin: true, opcode: .text, data: payload)).whenComplete { _ in
                self.close(code, on: channel)
            }
        }
        if channel.eventLoop.inEventLoop { write() } else { channel.eventLoop.execute(write) }
    }

    private func close(_ code: UInt16, on channel: Channel) {
        guard channel.isActive else { return }
        closing = true
        var data = channel.allocator.buffer(capacity: 2)
        data.writeInteger(code, endianness: .big)
        channel.writeAndFlush(WebSocketFrame(fin: true, opcode: .connectionClose, data: data)).whenComplete { _ in
            channel.closeAfterPeer()
        }
    }
}
