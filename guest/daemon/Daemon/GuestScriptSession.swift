// SPDX-License-Identifier: GPL-3.0-or-later
import Darwin
import Foundation
import IcliKit
import VphonedNative

enum GuestScriptSession {
    static func run() -> Int32 {
        let arguments = CommandLine.arguments
        switch arguments.count > 2 ? arguments[2] : "" {
        case "eval": return evaluate()
        case "repl": return interact()
        case "exec": return vp_session_exec()
        default: return 64
        }
    }

    private static func evaluate() -> Int32 {
        vp_session_detach()
        let source = readSource()
        _ = installProcess()
        let probe = evaluateProbe(source, api: answer)
        let line = reply(ok: probe.ok, output: probe.output, result: probe.result, error: probe.error)
        let encoded = (try? JSONSerialization.data(withJSONObject: line))
            ?? Data(#"{"ok":false,"message":"The reply could not be encoded","error":"The reply could not be encoded","output":""}"#.utf8)
        FileHandle.standardOutput.write(encoded + Data("\n".utf8))
        return probe.ok ? 0 : 65
    }

    private static func reply(ok: Bool, output: String, result: String?, error: String?) -> [String: Any] {
        var reply: [String: Any] = ["ok": ok, "output": output, "crashed": false]
        if let result { reply["result"] = result }
        if let error {
            reply["message"] = error
            reply["error"] = error
        }
        return reply
    }

    private static func readSource() -> String {
        var collected = Data()
        var bytes = [UInt8](repeating: 0, count: 16384)
        while true {
            let count = read(STDIN_FILENO, &bytes, bytes.count)
            if count > 0 {
                if collected.count < 4 << 20 { collected.append(bytes, count: count) }
                continue
            }
            if count < 0, errno == EINTR { continue }
            break
        }
        return String(decoding: collected, as: UTF8.self)
    }

    private static func interact() -> Int32 {
        vp_session_detach()
        let started = installProcess()
        guard started.ok else {
            fputs("\(started.error ?? "The session could not start")\n", stderr)
            return 70
        }
        print("vphoned session: api() reaches the guest API; proc.run(path, [args], input) runs a program.")
        return runProbeREPL(api: answer)
    }

    private static func installProcess() -> ProbeResult {
        evaluateProbe("""
        (function (global) {
          global.proc = {
            run: function (path, args, input) {
              return api('proc.run', {path: path, args: args || [], input: input === undefined ? null : input});
            },
          };
        })(this);
        """)
    }

    private static func answer(_ method: String, _ params: [String: Any]) throws -> Any {
        if method == "proc.run" { return try runProgram(params) }
        do {
            return try GuestAPI.execute(method: method, params: params)
        } catch let error as IcliError {
            throw error
        } catch let error as GuestAPIError {
            throw ProbeAPIError(code: error.code, message: error.description)
        } catch {
            throw ProbeAPIError(code: "operation_failed", message: String(describing: error))
        }
    }

    private static func runProgram(_ params: [String: Any]) throws -> [String: Any] {
        guard let path = params["path"] as? String, !path.isEmpty else {
            throw ProbeAPIError(code: "invalid_request", message: "proc.run needs a program path")
        }
        let words = [path] + (params["args"] as? [Any] ?? []).map { String(describing: $0) }
        var argv: [UnsafePointer<CChar>?] = words.map { UnsafePointer(strdup($0)) } + [nil]
        defer { argv.forEach { free(UnsafeMutablePointer(mutating: $0)) } }
        var status: Int32 = 0
        var output: UnsafeMutablePointer<CChar>?
        var errors: UnsafeMutablePointer<CChar>?
        defer {
            free(output)
            free(errors)
        }
        func spawn(_ input: UnsafePointer<CChar>?) -> Int32 {
            vp_spawn_collect(path, &argv, input, &status, &output, &errors)
        }
        let failure = if let input = params["input"] as? String {
            input.withCString { spawn($0) }
        } else {
            spawn(nil)
        }
        guard failure == 0 else {
            throw ProbeAPIError(code: "operation_failed", message: "\(path): \(String(cString: strerror(failure)))")
        }
        let signal = status & 0x7F
        return [
            "status": signal == 0 ? (status >> 8) & 0xFF : -1,
            "signal": signal != 0 && signal != 0x7F ? signal : NSNull(),
            "stdout": output.map { String(cString: $0) } ?? "",
            "stderr": errors.map { String(cString: $0) } ?? "",
        ]
    }
}
