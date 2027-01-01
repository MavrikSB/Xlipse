// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation

enum GuestFirstBootSettle {
    static let stagedSystemAppsPath = "/private/var/staged_system_apps"
    static let installdBusyCPUSeconds = 0.2

    struct Sample: Equatable, Sendable {
        var time: Double
        var stagedSystemApps: Int?
        var appCount: Int?
        var installdPID: Int?
        var installdCPUSeconds: Double?
        var dataMigrationDone: Bool?
    }

    static let migrationDomain = "com.apple.migration"
    static let migrationLastSystemVersionKey = "LastSystemVersion"
    static let migrationResultsKey = "DMLastMigrationResults"

    static let dataMigratorSuffix = "/com.apple.datamigrator.xpc/com.apple.datamigrator"

    static func dataMigrationDone(
        build: String?, lastSystemVersion: String?, lastResultsBuild: String?, migratorRunning: Bool,
    ) -> Bool? {
        guard let build, !build.isEmpty else { return nil }
        if lastSystemVersion == build || lastResultsBuild == build {
            return true
        }
        return migratorRunning ? false : nil
    }

    struct Verdict: Equatable, Sendable {
        var settled: Bool
        var reasons: [String]
        var installdCPUDelta: Double?
    }

    static func installdCPUDelta(from earlier: Sample, to later: Sample) -> Double? {
        guard let pid = later.installdPID, let cpu = later.installdCPUSeconds else { return 0 }
        if earlier.installdPID == pid, let before = earlier.installdCPUSeconds {
            return max(cpu - before, 0)
        }
        return cpu
    }

    static func evaluate(_ samples: [Sample], stablePolls: Int) -> Verdict {
        let needed = max(stablePolls, 2)
        let window = Array(samples.suffix(needed))
        let lastDelta = window.count >= 2 ? installdCPUDelta(from: window[window.count - 2], to: window[window.count - 1]) : nil
        var reasons: [String] = []
        if window.count < needed {
            reasons.append("\(window.count) of \(needed) polls so far")
        }
        if let latest = window.last {
            switch latest.stagedSystemApps {
            case nil:
                reasons.append("staged_system_apps could not be read")
            case let count? where count > 0:
                reasons.append("staged_system_apps has \(count) entries")
            default:
                if window.contains(where: { ($0.stagedSystemApps ?? 1) != 0 }) {
                    reasons.append("staged_system_apps only just emptied")
                }
            }
            let counts = window.map(\.appCount)
            if counts.contains(where: { $0 == nil }) {
                reasons.append("app count unavailable")
            } else if Set(counts.compactMap(\.self)).count > 1 {
                let values = counts.compactMap(\.self).map(String.init).joined(separator: " → ")
                reasons.append("app count changed: \(values)")
            }
        }
        for (earlier, later) in zip(window, window.dropFirst()) {
            if let delta = installdCPUDelta(from: earlier, to: later), delta >= installdBusyCPUSeconds {
                reasons.append(String(format: "installd used %.2f s CPU between polls", delta))
                break
            }
        }
        if window.last?.dataMigrationDone == false {
            reasons.append("data migration has not finished")
        }
        return Verdict(settled: reasons.isEmpty, reasons: reasons, installdCPUDelta: lastDelta)
    }
}
