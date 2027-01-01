// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation
import Security
import CryptoKit

nonisolated(unsafe) var failures = 0
nonisolated(unsafe) var checks = 0

func expect(_ condition: Bool, _ message: @autoclosure () -> String, line: Int = #line) {
    checks += 1
    if !condition {
        failures += 1
        print("FAIL line \(line): \(message())")
    }
}

func expectEqual<T: Equatable>(_ actual: T, _ expected: T, _ message: String = "", line: Int = #line) {
    expect(actual == expected, "\(message) expected \(expected), got \(actual)", line: line)
}

func caughtMessage(_ body: () throws -> Void) -> String? {
    do {
        try body()
        return nil
    } catch let error as GuestAPIError {
        return error.description
    } catch {
        return nil
    }
}

func caughtCode(_ body: () throws -> Void) -> String? {
    do {
        try body()
        return nil
    } catch let error as GuestAPIError {
        return error.code
    } catch {
        return nil
    }
}

final class FakeSPI: @unchecked Sendable {
    var stores: [Int32: [Data]] = [:]
    var sharedKeyspace = true
    var store: [Data] {
        get { stores[key(3)] ?? [] }
        set { stores[key(3)] = newValue }
    }
    var calls: [String] = []
    var domainCodes: [Int32] = []

    var forDomainReturnsNull = false
    let handle = OpaquePointer(bitPattern: 0x1)!

    var setStatus: OSStatus = errSecSuccess
    var setApplies = true

    var removeStatus: OSStatus = errSecSuccess
    var removeApplies = true

    var copyAllStatus: OSStatus = errSecSuccess
    var copyAllCount = 0
    var copyAllOverride: ((_ index: Int, _ store: [Data]) -> (OSStatus, CFArray?))?

    var setInvocations = 0
    let setEntered = DispatchSemaphore(value: 0)
    let setGate = DispatchSemaphore(value: 0)
    var blockFirstSet = false
    var failSecondSet = false

    init(store: [Data] = []) { self.store = store }

    private func key(_ code: Int32) -> Int32 { sharedKeyspace ? 0 : code }
    private func key(_ handle: OpaquePointer) -> Int32 { key(Int32(Int(bitPattern: handle))) }

    static func der(of cert: SecCertificate) -> Data { SecCertificateCopyData(cert) as Data }

    static func contents(from store: [Data]) -> CFArray {
        (store.map { [$0, NSNull()] as [Any] }) as CFArray
    }

    static func malformedOneItem() -> CFArray { [[Data([0x30, 0x00])] as [Any]] as CFArray }

    static func malformedBadDER() -> CFArray { [[Data([0x00, 0x01, 0x02]), NSNull()] as [Any]] as CFArray }

    func spi() -> GuestTrustStore.SPI {
        GuestTrustStore.SPI(
            forDomain: { code in
                self.calls.append("forDomain")
                self.domainCodes.append(code)
                if self.forDomainReturnsNull { return nil }
                return OpaquePointer(bitPattern: Int(code))!
            },
            set: { handle, cert in
                self.calls.append("set")
                let n = self.setInvocations
                self.setInvocations += 1
                if self.blockFirstSet && n == 0 {
                    self.setEntered.signal()
                    self.setGate.wait()
                }
                if self.setApplies { self.stores[self.key(handle), default: []].append(FakeSPI.der(of: cert)) }
                if self.failSecondSet && n == 1 { return errSecIO }
                return self.setStatus
            },
            remove: { handle, cert in
                self.calls.append("remove")
                if self.removeApplies {
                    let der = FakeSPI.der(of: cert)
                    self.stores[self.key(handle)]?.removeAll { $0 == der }
                }
                return self.removeStatus
            },
            copyAll: { handle in
                self.calls.append("copyAll")
                let index = self.copyAllCount
                self.copyAllCount += 1
                let store = self.stores[self.key(handle)] ?? []
                if let override = self.copyAllOverride { return override(index, store) }
                return (self.copyAllStatus, FakeSPI.contents(from: store))
            })
    }
}

func pem(fromDER der: Data) -> String {
    let body = der.base64EncodedString(options: [.lineLength64Characters, .endLineWithLineFeed])
    return "-----BEGIN CERTIFICATE-----\n" + body + "\n-----END CERTIFICATE-----\n"
}

func unavailableSPI() throws -> GuestTrustStore.SPI {
    throw GuestAPIError.operationFailed(
        "The trust-store SPI SecTrustStoreCopyAll could not be resolved via dlsym; this guest build does not export it.")
}

@main
enum TrustStoreTests {
    static func main() {
        certificateCountReject()
        subjectSummarySanitization()
        subjectSummaryFromFixture()
        print("trust-store: \(checks) checks, \(failures) failures")
        exit(failures == 0 ? 0 : 1)
    }

    static func certificateCountReject() {
        let block = "-----BEGIN CERTIFICATE-----\nQQ==\n-----END CERTIFICATE-----\n"
        let two = caughtMessage { try GuestTrustStore.validate(pem: block + block) }
        expect(two?.contains("2 certificates") == true && two?.contains("exactly one") == true,
               "two-cert bundle rejected naming the limit, got \(String(describing: two))")

        let one = caughtMessage { try GuestTrustStore.validate(pem: block) }
        expect(one == nil, "single-cert PEM passes validate, got \(String(describing: one))")

        expect(GuestTrustStore.sha256(fromHex: "zz" + String(repeating: "0", count: 62)) == nil, "non-hex sha256 rejected")
        expect(GuestTrustStore.sha256(fromHex: String(repeating: "a", count: 63)) == nil, "short sha256 rejected")
        expect(GuestTrustStore.sha256(fromHex: String(repeating: "a", count: 65)) == nil, "over-length sha256 rejected")
        expectEqual(GuestTrustStore.sha256(fromHex: String(repeating: "Ab", count: 32)), Data(repeating: 0xAB, count: 32),
                    "valid 64-hex sha256 parses case-insensitively")
    }

    static func subjectSummarySanitization() {
        expectEqual(GuestTrustStore.sanitize(summary: "A\rB\u{1b}C"), "A B C", "CR and ESC each become a space")
        expectEqual(GuestTrustStore.sanitize(summary: "ok\u{00}\u{1f}\u{7f}!"), "ok   !",
                    "NUL, unit-separator and DEL each become a space")
        expectEqual(GuestTrustStore.sanitize(summary: "clean name"), "clean name", "a clean summary is unchanged")
        expectEqual(GuestTrustStore.sanitize(summary: ""), "", "an empty summary stays empty")
        expectEqual(GuestTrustStore.sanitize(summary: "\u{20}~\u{80}é"), "\u{20}~\u{80}é",
                    "0x20, 0x7E and non-ASCII are untouched")
    }

    static func subjectSummaryFromFixture() {
        expectEqual(GuestTrustStore.subjectSummary(fromCertificateDER: Data([0x00, 0x01, 0x02])), "",
                    "a cert with no summary renders empty")
        expectEqual(GuestTrustStore.subjectSummary(fromCertificateDER: Data()), "", "empty DER renders empty")

        guard CommandLine.arguments.count > 1 else {
            print("FAIL: fixture CA DER path not supplied as argv[1]")
            failures += 1
            return
        }
        let path = CommandLine.arguments[1]
        guard let der = try? Data(contentsOf: URL(fileURLWithPath: path)) else {
            print("FAIL: cannot read fixture CA DER at \(path)")
            failures += 1
            return
        }
        expectEqual(GuestTrustStore.subjectSummary(fromCertificateDER: der), "Test CA",
                    "fixture CA renders its common-name summary")
        let sha256 = Data(SHA256Shim.hash(der))
        spiFlow(der: der, sha256: sha256)
        caDispatchFlow(der: der, sha256: sha256)
    }

    static func caDispatchFlow(der: Data, sha256: Data) {
        let certPEM = pem(fromDER: der)
        let hex = GuestTrustStore.hexString(sha256)

        do {
            let fake = FakeSPI()
            let reply = try? GuestSecurityCADispatch.install(["pem": certPEM], resolveSPI: fake.spi)
            expectEqual(reply?["sha256"] as? String, hex, "ca_install reply sha256 is the DER digest hex")
            expectEqual(reply?["subject"] as? String, "Test CA", "ca_install reply subject is the summary")
            expectEqual(reply?["domain"] as? String, "user", "ca_install with no admin param defaults to domain user")
            expectEqual(reply?.keys.sorted(), ["domain", "sha256", "subject"], "ca_install reply has exactly sha256,subject,domain")
            expect(fake.store.contains(der), "ca_install wires through to the trust-store install")
        }
        func jsonValue(_ literal: String) -> Any {
            let object = try! JSONSerialization.jsonObject(with: Data("{\"v\":\(literal)}".utf8)) as! [String: Any]
            return object["v"]!
        }
        do {
            let fake = FakeSPI()
            let reply = try? GuestSecurityCADispatch.install(["pem": certPEM, "admin": jsonValue("true")], resolveSPI: fake.spi)
            expectEqual(reply?["domain"] as? String, "admin", "ca_install admin:true (JSON bool) reports domain admin")
            expect(fake.store.contains(der), "ca_install admin:true wires through to the trust-store install")
            let off = FakeSPI()
            let offReply = try? GuestSecurityCADispatch.install(["pem": certPEM, "admin": jsonValue("false")], resolveSPI: off.spi)
            expectEqual(offReply?["domain"] as? String, "user", "ca_install admin:false (JSON bool) reports domain user")
        }
        for bad in [jsonValue("1"), jsonValue("0"), jsonValue("\"true\"")] {
            let fake = FakeSPI()
            let code = caughtCode { _ = try GuestSecurityCADispatch.install(["pem": certPEM, "admin": bad], resolveSPI: fake.spi) }
            let message = caughtMessage { _ = try GuestSecurityCADispatch.install(["pem": certPEM, "admin": bad], resolveSPI: fake.spi) }
            expectEqual(code, "invalid_param", "JSON non-boolean admin \(bad) is invalidRequest")
            expect(message?.contains("admin must be a boolean") == true, "non-boolean admin names admin, got \(String(describing: message))")
            expect(fake.calls.isEmpty && fake.store.isEmpty, "non-boolean admin makes no SPI call, calls=\(fake.calls)")
        }
        for bad in [[:] as [String: Any], ["pem": ""], ["pem": 7]] {
            let fake = FakeSPI()
            let message = caughtMessage { _ = try GuestSecurityCADispatch.install(bad, resolveSPI: fake.spi) }
            expect(message?.contains("pem is required") == true,
                   "ca_install rejects missing/empty pem naming pem, got \(String(describing: message))")
            expect(fake.calls.isEmpty, "ca_install makes no SPI call on a bad pem, calls=\(fake.calls)")
        }

        do {
            let fake = FakeSPI(store: [der])
            let reply = try? GuestSecurityCADispatch.remove(["sha256": hex], resolveSPI: fake.spi)
            expectEqual(reply?["removed"] as? Bool, true, "ca_remove reply removed is true")
            expectEqual(reply?["sha256"] as? String, hex, "ca_remove reply echoes the normalized hex")
            expectEqual(reply?.keys.sorted(), ["removed", "sha256"], "ca_remove reply has only removed,sha256")
            expect(fake.store.isEmpty, "ca_remove wires through to the trust-store remove")
        }

        for bad in [[:] as [String: Any], ["sha256": ""], ["sha256": 5]] {
            let fake = FakeSPI()
            let message = caughtMessage { _ = try GuestSecurityCADispatch.remove(bad, resolveSPI: fake.spi) }
            expect(message?.contains("sha256 is required") == true,
                   "ca_remove rejects \(bad) naming sha256, got \(String(describing: message))")
            expect(fake.calls.isEmpty, "ca_remove makes no SPI call on a bad sha256 \(bad), calls=\(fake.calls)")
        }

        do {
            let fake = FakeSPI(store: [der])
            let reply = try? GuestSecurityCADispatch.list(resolveSPI: fake.spi)
            expectEqual(reply?.keys.sorted(), ["anchors"], "ca_list reply has only anchors")
            let anchors = reply?["anchors"] as? [[String: Any]]
            expectEqual(anchors?.count, 1, "ca_list returns one anchor for one installed cert")
            expectEqual(anchors?.first?["sha256"] as? String, hex, "ca_list anchor sha256 is the digest hex")
            expectEqual(anchors?.first?["subject"] as? String, "Test CA", "ca_list anchor subject is the summary")
            expectEqual(anchors?.first?.keys.sorted(), ["sha256", "subject"], "ca_list anchor has only sha256,subject (no domains)")
        }
    }

    static func spiFlow(der: Data, sha256: Data) {
        let certPEM = pem(fromDER: der)
        let hex = GuestTrustStore.hexString(sha256)
        let otherHex = GuestTrustStore.hexString(Data(repeating: 0xAB, count: 32))

        do {
            let fake = FakeSPI()
            let anchor = try? GuestTrustStore.install(pem: certPEM, resolveSPI: fake.spi)
            expect(anchor?.anchor.sha256 == sha256, "install returns the anchor with the DER's sha256")
            expect(fake.calls.contains("set"), "install calls SecTrustStoreSetTrustSettings")
            let listed = try? GuestTrustStore.list(resolveSPI: fake.spi)
            expect(listed?.count == 1 && listed?.first?.sha256 == sha256, "list shows the installed anchor")
            expect(listed?.first?.subject == "Test CA", "list renders the subject summary")
            let removedHex = try? GuestTrustStore.removeAnchor(sha256Hex: hex, resolveSPI: fake.spi)
            expectEqual(removedHex, hex, "remove returns the normalized hex")
            expect(fake.store.isEmpty, "remove clears the admin store")
        }

        do {
            let fake = FakeSPI()
            fake.sharedKeyspace = false
            let user = try? GuestTrustStore.install(pem: certPEM, resolveSPI: fake.spi)
            expect(user?.domain == .user && fake.stores[2] == [der], "a user install writes the user store")
            let afterUser = try? GuestTrustStore.list(resolveSPI: fake.spi)
            expect(afterUser?.isEmpty == true, "with split domains, list does not show a user install")
            _ = try? GuestTrustStore.install(pem: certPEM, admin: true, resolveSPI: fake.spi)
            let afterAdmin = try? GuestTrustStore.list(resolveSPI: fake.spi)
            expect(afterAdmin?.first?.sha256 == sha256, "with split domains, list shows an admin install")
        }

        do {
            let fake = FakeSPI(store: [der])
            let anchor = try? GuestTrustStore.install(pem: certPEM, resolveSPI: fake.spi)
            expect(anchor?.anchor.sha256 == sha256, "idempotent re-install of a pre-present cert succeeds")
        }

        do {
            let fake = FakeSPI()
            fake.setApplies = false
            let message = caughtMessage { _ = try GuestTrustStore.install(pem: certPEM, resolveSPI: fake.spi) }
            expect(message?.contains("SecTrustStoreSetTrustSettings") == true
                && message?.contains("SecTrustStoreCopyAll") == true
                && message?.contains("not present in the user trust store after the write") == true,
                "(a) cert-absent install names both SPIs and the not-present cause, got \(String(describing: message))")
            expect(fake.calls.contains("remove"), "(a) a not-pre-present failed install rolls back with remove")
            expect(fake.store.isEmpty, "(a) rollback leaves nothing installed")
        }

        do {
            let fake = FakeSPI()
            fake.setApplies = false
            let message = caughtMessage { _ = try GuestTrustStore.install(pem: certPEM, admin: true, resolveSPI: fake.spi) }
            expect(message?.contains("not present in the admin trust store after the write") == true,
                "(a-admin) admin post-write-failure names the admin trust store, got \(String(describing: message))")
            expect(message?.contains("user trust store") != true,
                "(a-admin) the error names the admin, not the user, trust store, got \(String(describing: message))")
            expect(fake.calls.contains("remove"), "(a-admin) a not-pre-present failed admin install rolls back with remove")
            expect(!fake.domainCodes.isEmpty && fake.domainCodes.allSatisfy { $0 == 3 },
                "(a-admin) the compensating remove runs against the admin domain (code 3), codes=\(fake.domainCodes)")
            expect(fake.store.isEmpty, "(a-admin) admin rollback leaves nothing installed")
        }

        do {
            let fake = FakeSPI()
            fake.setStatus = errSecIO
            fake.setApplies = true
            let message = caughtMessage { _ = try GuestTrustStore.install(pem: certPEM, resolveSPI: fake.spi) }
            expect(message?.contains("SecTrustStoreSetTrustSettings failed") == true,
                   "(b0) write-failed install names SecTrustStoreSetTrustSettings, got \(String(describing: message))")
            expect(fake.calls.contains("remove"), "(b0) a landed-but-failed write is rolled back")
            expect(fake.store.isEmpty, "(b0) rollback removes the landed cert")
        }

        do {
            let fake = FakeSPI(store: [der])
            fake.setStatus = errSecIO
            let message = caughtMessage { _ = try GuestTrustStore.install(pem: certPEM, resolveSPI: fake.spi) }
            expect(message?.contains("SecTrustStoreSetTrustSettings failed") == true,
                   "(b0) failed re-install surfaces the SPI error")
            expect(!fake.calls.contains("remove"), "(b0) a pre-present cert is never rolled back")
            expect(fake.store.contains(der), "(b0) the pre-present cert stays installed")
        }

        do {
            let listFail = FakeSPI()
            listFail.copyAllStatus = errSecIO
            let listMessage = caughtMessage { _ = try GuestTrustStore.list(resolveSPI: listFail.spi) }
            expect(listMessage?.contains("SecTrustStoreCopyAll failed") == true,
                   "(b) list surfaces a CopyAll failure, got \(String(describing: listMessage))")

            let removeFail = FakeSPI(store: [der])
            removeFail.removeStatus = errSecIO
            removeFail.removeApplies = false
            let removeMessage = caughtMessage { _ = try GuestTrustStore.removeAnchor(sha256Hex: hex, resolveSPI: removeFail.spi) }
            expect(removeMessage?.contains("SecTrustStoreRemoveCertificate failed") == true,
                   "(b) remove surfaces a RemoveCertificate failure, got \(String(describing: removeMessage))")
            expect(removeFail.store.contains(der), "(b) a failed remove leaves the cert installed")
        }

        do {
            let fake = FakeSPI()
            fake.forDomainReturnsNull = true
            let message = caughtMessage { _ = try GuestTrustStore.install(pem: certPEM, resolveSPI: fake.spi) }
            expect(message?.contains("SecTrustStoreForDomain returned NULL") == true,
                   "(b1) NULL store names SecTrustStoreForDomain, got \(String(describing: message))")
            expect(!fake.calls.contains("set") && !fake.calls.contains("remove") && !fake.calls.contains("copyAll"),
                   "(b1) NULL store makes no set/remove/copyAll call, calls=\(fake.calls)")
        }

        for (label, contents) in [("one-item", FakeSPI.malformedOneItem()), ("bad-DER", FakeSPI.malformedBadDER())] {
            let fake = FakeSPI()
            fake.copyAllOverride = { _, _ in (errSecSuccess, contents) }
            let message = caughtMessage { _ = try GuestTrustStore.install(pem: certPEM, resolveSPI: fake.spi) }
            expect(message?.contains("SecTrustStoreCopyAll") == true,
                   "(c) pre-write \(label) names CopyAll, got \(String(describing: message))")
            expect(!fake.calls.contains("set"), "(c) pre-write-bad \(label) never calls set, calls=\(fake.calls)")
        }
        do {
            let fake = FakeSPI()
            fake.copyAllOverride = { index, _ in (index == 0 ? errSecIO : errSecSuccess, nil) }
            let message = caughtMessage { _ = try GuestTrustStore.install(pem: certPEM, resolveSPI: fake.spi) }
            expect(message?.contains("SecTrustStoreCopyAll failed") == true,
                   "(c) pre-write non-zero CopyAll names CopyAll, got \(String(describing: message))")
            expect(!fake.calls.contains("set"), "(c) pre-write non-zero CopyAll never calls set")
        }
        do {
            let fake = FakeSPI()
            fake.copyAllOverride = { index, store in
                index == 1 ? (errSecSuccess, FakeSPI.malformedOneItem()) : (errSecSuccess, FakeSPI.contents(from: store))
            }
            let message = caughtMessage { _ = try GuestTrustStore.install(pem: certPEM, resolveSPI: fake.spi) }
            expect(message?.contains("SecTrustStoreCopyAll") == true,
                   "(c) post-write malformed CopyAll names CopyAll, got \(String(describing: message))")
            expect(fake.calls.contains("set") && fake.calls.contains("remove"),
                   "(c) post-write malformed CopyAll rolls back after the write")
        }
        do {
            let listFake = FakeSPI()
            listFake.copyAllOverride = { _, _ in (errSecSuccess, FakeSPI.malformedBadDER()) }
            expect(caughtMessage { _ = try GuestTrustStore.list(resolveSPI: listFake.spi) }?.contains("SecTrustStoreCopyAll") == true,
                   "(c) list surfaces a malformed CopyAll naming CopyAll")

            let removeFake = FakeSPI()
            removeFake.copyAllOverride = { _, _ in (errSecSuccess, FakeSPI.malformedOneItem()) }
            expect(caughtMessage { _ = try GuestTrustStore.removeAnchor(sha256Hex: hex, resolveSPI: removeFake.spi) }?
                .contains("SecTrustStoreCopyAll") == true,
                   "(c) remove surfaces a malformed CopyAll naming CopyAll")
            expect(!removeFake.calls.contains("remove"), "(c) a malformed find never calls RemoveCertificate")
        }

        do {
            for (method, message) in [
                ("install", caughtMessage { _ = try GuestTrustStore.install(pem: certPEM, resolveSPI: unavailableSPI) }),
                ("remove", caughtMessage { _ = try GuestTrustStore.removeAnchor(sha256Hex: hex, resolveSPI: unavailableSPI) }),
                ("list", caughtMessage { _ = try GuestTrustStore.list(resolveSPI: unavailableSPI) }),
            ] {
                expect(message?.contains("could not be resolved via dlsym") == true,
                       "(d) \(method) surfaces the SPI-unavailable error, got \(String(describing: message))")
            }
            let empty = FakeSPI()
            let message = caughtMessage { _ = try GuestTrustStore.removeAnchor(sha256Hex: otherHex, resolveSPI: empty.spi) }
            expect(message?.contains("No installed CA has sha256") == true,
                   "(d) remove of an absent sha256 is notFound, got \(String(describing: message))")
            expect(!empty.calls.contains("remove"), "(d) an absent-sha256 remove calls no RemoveCertificate")
            expect(message?.contains("sha256 \(otherHex) in") == true,
                   "(d) not-found names the exact requested sha256, got \(String(describing: message))")
            do {
                try GuestTrustStore.removeAnchor(sha256Hex: otherHex, resolveSPI: FakeSPI().spi)
                expect(false, "(d) absent-sha256 remove should throw")
            } catch let error as GuestAPIError {
                if case let .notFound(_, hint) = error {
                    expect(hint?.contains("ca_list") == true, "(d) not-found hint names ca_list, got \(String(describing: hint))")
                } else {
                    expect(false, "(d) absent-sha256 remove is notFound, got \(error)")
                }
            } catch {
                expect(false, "(d) unexpected error \(error)")
            }
        }

        do {
            let fake = FakeSPI()
            fake.setApplies = false
            fake.removeStatus = errSecIO
            let message = caughtMessage { _ = try GuestTrustStore.install(pem: certPEM, resolveSPI: fake.spi) }
            expect(message?.contains("SecTrustStoreSetTrustSettings") == true
                && message?.contains("SecTrustStoreRemoveCertificate") == true
                && message?.contains("may still be installed") == true
                && message?.contains("security.ca_list") == true,
                "(e) undo failure names both SPIs and the recovery path, got \(String(describing: message))")
        }

        do {
            let fake = FakeSPI(store: [der])
            fake.removeApplies = false
            let message = caughtMessage { _ = try GuestTrustStore.removeAnchor(sha256Hex: hex, resolveSPI: fake.spi) }
            expect(message?.contains("removal did not take effect") == true,
                   "(f) an ineffective remove errors, got \(String(describing: message))")
        }

        do {
            let fake = FakeSPI()
            fake.blockFirstSet = true
            fake.failSecondSet = true
            let group = DispatchGroup()
            group.enter()
            DispatchQueue.global().async {
                _ = try? GuestTrustStore.install(pem: certPEM, resolveSPI: fake.spi)
                group.leave()
            }
            fake.setEntered.wait()
            let copyAllWhileBlocked = fake.copyAllCount
            group.enter()
            DispatchQueue.global().async {
                _ = try? GuestTrustStore.install(pem: certPEM, resolveSPI: fake.spi)
                group.leave()
            }
            Thread.sleep(forTimeInterval: 0.2)
            expectEqual(fake.copyAllCount, copyAllWhileBlocked,
                        "(g) the second install's pre-check does not run while the first holds the serial queue")
            expectEqual(copyAllWhileBlocked, 1, "(g) only the first install's pre-check ran before the block")
            fake.setGate.signal()
            group.wait()
            let listed = try? GuestTrustStore.list(resolveSPI: fake.spi)
            expect(listed?.contains { $0.sha256 == sha256 } == true, "(g) the cert is listed after both installs finish")
        }

        installRejects(der: der, certPEM: certPEM)
        removeRejects()
        spiFailureCoverage(der: der, certPEM: certPEM, hex: hex)
    }

    static func installRejects(der: Data, certPEM: String) {
        let limit = GuestTrustStore.maxPEMBytes
        let begin = "-----BEGIN CERTIFICATE-----"
        let end = "-----END CERTIFICATE-----"
        func padded(to bytes: Int) -> String { certPEM + String(repeating: " ", count: bytes - certPEM.utf8.count) }

        do {
            let fake = FakeSPI()
            let message = caughtMessage { _ = try GuestTrustStore.install(pem: padded(to: limit + 1), resolveSPI: fake.spi) }
            expect(message?.contains("64 KiB") == true, "PEM of 64 KiB + 1 rejected naming the limit, got \(String(describing: message))")
            expect(fake.calls.isEmpty, "oversize PEM makes no SPI call, calls=\(fake.calls)")

            let ok = FakeSPI()
            let anchor = try? GuestTrustStore.install(pem: padded(to: limit), resolveSPI: ok.spi)
            expect(anchor != nil && ok.store.contains(der), "a valid PEM of exactly 64 KiB is accepted")
        }

        let rejects: [(label: String, pem: String, needle: String)] = [
            ("bad base64", begin + "\n!!!not base64!!!\n" + end + "\n", "not valid base64"),
            ("non-DER base64", begin + "\nAAECAw==\n" + end + "\n", "not a valid DER X.509"),
            ("no BEGIN marker", "just some text, not PEM", "not PEM-encoded"),
            ("multi-cert bundle", certPEM + certPEM, "exactly one"),
        ]
        for reject in rejects {
            let fake = FakeSPI()
            let message = caughtMessage { _ = try GuestTrustStore.install(pem: reject.pem, resolveSPI: fake.spi) }
            expect(message?.contains(reject.needle) == true,
                   "\(reject.label) rejected with '\(reject.needle)', got \(String(describing: message))")
            expect(fake.calls.isEmpty, "\(reject.label) makes no SPI call, calls=\(fake.calls)")
            expect(fake.store.isEmpty, "\(reject.label) installs nothing")
        }
    }

    static func removeRejects() {
        let cases: [(label: String, value: String)] = [
            ("non-hex", "ZZ" + String(repeating: "0", count: 62)),
            ("uppercase hex", String(repeating: "A", count: 64)),
            ("63 chars", String(repeating: "a", count: 63)),
            ("65 chars", String(repeating: "a", count: 65)),
        ]
        for c in cases {
            let fake = FakeSPI()
            let code = caughtCode { _ = try GuestTrustStore.removeAnchor(sha256Hex: c.value, resolveSPI: fake.spi) }
            let message = caughtMessage { _ = try GuestTrustStore.removeAnchor(sha256Hex: c.value, resolveSPI: fake.spi) }
            expectEqual(code, "invalid_param", "\(c.label) remove is invalidRequest")
            expect(message?.contains(c.value) == true, "\(c.label) remove names the value, got \(String(describing: message))")
            expect(fake.calls.isEmpty, "\(c.label) remove makes no SPI call, calls=\(fake.calls)")
        }
    }

    static func spiFailureCoverage(der: Data, certPEM: String, hex: String) {
        do {
            let removeFake = FakeSPI(store: [der])
            removeFake.forDomainReturnsNull = true
            let removeMessage = caughtMessage { _ = try GuestTrustStore.removeAnchor(sha256Hex: hex, resolveSPI: removeFake.spi) }
            expect(removeMessage?.contains("SecTrustStoreForDomain returned NULL") == true,
                   "NULL store remove names SecTrustStoreForDomain, got \(String(describing: removeMessage))")
            expect(!removeFake.calls.contains("copyAll") && !removeFake.calls.contains("remove"),
                   "NULL store remove makes no copyAll/remove call, calls=\(removeFake.calls)")

            let listFake = FakeSPI(store: [der])
            listFake.forDomainReturnsNull = true
            let listMessage = caughtMessage { _ = try GuestTrustStore.list(resolveSPI: listFake.spi) }
            expect(listMessage?.contains("SecTrustStoreForDomain returned NULL") == true,
                   "NULL store list names SecTrustStoreForDomain, got \(String(describing: listMessage))")
            expect(!listFake.calls.contains("copyAll") && !listFake.calls.contains("remove"),
                   "NULL store list makes no copyAll/remove call, calls=\(listFake.calls)")
        }

        do {
            let fake = FakeSPI()
            fake.copyAllOverride = { index, store in
                index == 1 ? (errSecIO, nil) : (errSecSuccess, FakeSPI.contents(from: store))
            }
            let message = caughtMessage { _ = try GuestTrustStore.install(pem: certPEM, resolveSPI: fake.spi) }
            expect(message?.contains("SecTrustStoreCopyAll failed") == true,
                   "post-write non-zero CopyAll surfaces the original CopyAll failure, got \(String(describing: message))")
            expect(fake.calls.contains("set") && fake.calls.contains("remove"),
                   "post-write non-zero CopyAll rolls back, calls=\(fake.calls)")
            expect(fake.store.isEmpty, "post-write non-zero CopyAll leaves nothing installed")
        }

        do {
            let user = FakeSPI()
            let userResult = try? GuestTrustStore.install(pem: certPEM, resolveSPI: user.spi)
            expectEqual(userResult?.domain.name, "user", "install defaults to the user domain")
            expectEqual(user.domainCodes, [2], "user install opens only the user store")
            let admin = FakeSPI()
            let adminResult = try? GuestTrustStore.install(pem: certPEM, admin: true, resolveSPI: admin.spi)
            expectEqual(adminResult?.domain.name, "admin", "install admin:true reports the admin domain")
            expectEqual(admin.domainCodes, [3], "admin install opens only the admin store")
        }

        crossDomainVisibility(der: der, hex: hex)

        do {
            let listFake = FakeSPI(store: [der])
            listFake.forDomainReturnsNull = true
            let message = caughtMessage { _ = try GuestTrustStore.list(resolveSPI: listFake.spi) }
            expect(message?.contains("SecTrustStoreForDomain returned NULL") == true,
                   "(k) list: a NULL store handle names SecTrustStoreForDomain, got \(String(describing: message))")
            expect(!listFake.calls.contains("copyAll"), "(k) list: no CopyAll on an unavailable store")

            let removeFake = FakeSPI(store: [der])
            removeFake.forDomainReturnsNull = true
            let removeMessage = caughtMessage { _ = try GuestTrustStore.removeAnchor(sha256Hex: hex, resolveSPI: removeFake.spi) }
            expect(removeMessage?.contains("SecTrustStoreForDomain returned NULL") == true,
                   "(k) remove: a NULL store handle names SecTrustStoreForDomain, got \(String(describing: removeMessage))")
            expect(!removeFake.calls.contains("remove"),
                   "(k) remove makes no RemoveCertificate call when the store is unavailable, calls=\(removeFake.calls)")
        }

        do {
            let fake = FakeSPI()
            fake.copyAllOverride = { index, store in
                index == 0 ? (errSecParam, nil) : (errSecSuccess, FakeSPI.contents(from: store))
            }
            let anchor = try? GuestTrustStore.install(pem: certPEM, resolveSPI: fake.spi)
            expect(anchor != nil && fake.calls.contains("set"), "pre-write CopyAll -50 is an empty store: install proceeds to set")
        }

        do {
            let fake = FakeSPI()
            fake.copyAllOverride = { index, store in
                index == 1 ? (errSecParam, nil) : (errSecSuccess, FakeSPI.contents(from: store))
            }
            var succeeded = false
            let message = caughtMessage { _ = try GuestTrustStore.install(pem: certPEM, resolveSPI: fake.spi); succeeded = true }
            expect(!succeeded, "(h) post-write CopyAll -50 never reports success")
            expect(message?.contains("not present in the user trust store after the write") == true,
                   "(h) post-write -50 reports not-present-after-write, got \(String(describing: message))")
            expect(fake.calls.contains("remove") && fake.store.isEmpty, "(h) post-write -50 rolls back with RemoveCertificate, calls=\(fake.calls)")
        }

        do {
            let empty = FakeSPI()
            empty.copyAllStatus = errSecParam
            expectEqual((try? GuestTrustStore.list(resolveSPI: empty.spi))?.count, 0, "(i) list with CopyAll -50 is empty")
            let real = FakeSPI()
            real.copyAllStatus = -25300
            let message = caughtMessage { _ = try GuestTrustStore.list(resolveSPI: real.spi) }
            expect(message?.contains("SecTrustStoreCopyAll") == true && message?.contains("-25300") == true,
                   "(i) list with CopyAll -25300 is an SPI error naming SecTrustStoreCopyAll, got \(String(describing: message))")
        }

        do {
            let fake = FakeSPI(store: [der])
            fake.copyAllStatus = errSecParam
            let message = caughtMessage { _ = try GuestTrustStore.removeAnchor(sha256Hex: hex, resolveSPI: fake.spi) }
            expect(message?.contains("No installed CA has sha256") == true, "(j) first-enum -50 is not-found, got \(String(describing: message))")
            expect(!fake.calls.contains("remove"), "(j) first-enum -50 calls no RemoveCertificate, calls=\(fake.calls)")

            let after = FakeSPI(store: [der])
            after.copyAllOverride = { index, store in
                index == 1 ? (errSecParam, nil) : (errSecSuccess, FakeSPI.contents(from: store))
            }
            let removed = try? GuestTrustStore.removeAnchor(sha256Hex: hex, resolveSPI: after.spi)
            expectEqual(removed, hex, "(j) post-remove re-check -50 reports removed")
            expect(after.calls.contains("remove") && after.store.isEmpty, "(j) remove was called and the store is empty")
        }
    }

    static func crossDomainVisibility(der: Data, hex: String) {
        let sha256 = SHA256Shim.hash(der)
        let fake = FakeSPI()
        _ = try? GuestTrustStore.install(pem: pem(fromDER: der), resolveSPI: fake.spi)
        let listed = try? GuestTrustStore.list(resolveSPI: fake.spi)
        expect(listed?.count == 1 && listed?.first?.sha256 == sha256,
               "(a) a user-domain install is visible through the admin enumeration handle")
        _ = try? GuestTrustStore.removeAnchor(sha256Hex: hex, resolveSPI: fake.spi)
        expect(fake.store.isEmpty,
               "(b) a user-domain install is removable through the admin handle")
        expect(fake.domainCodes.contains(2) && fake.domainCodes.contains(3),
               "distinct per-domain handles (user 2, admin 3) were used over one shared store, codes=\(fake.domainCodes)")
    }
}

enum SHA256Shim {
    static func hash(_ data: Data) -> Data { Data(SHA256.hash(data: data)) }
}
