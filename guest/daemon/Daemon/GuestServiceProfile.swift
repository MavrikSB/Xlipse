// SPDX-License-Identifier: GPL-3.0-or-later
import Foundation

enum GuestServiceProfile {
    static let listVersion = 4
    static let recordPath = "/var/db/vphoned/service-profile.plist"
    static let trimmed = "trimmed"
    static let none = "none"

    struct Group: Sendable {
        let name: String
        let byDefault: Bool
        let summary: String
        let labels: [String]
    }

    static func groups(iosMajor: Int) -> [Group]? {
        switch iosMajor {
        case 26: groups26
        case 27: groups27
        default: nil
        }
    }

    static let supportedMajors = [26, 27]

    static func catalog(base: [String]) -> [Group] {
        [
            Group(
                name: "base", byDefault: true,
                summary: "Siri and intelligence, Find My, Wallet/NFC/SE, Watch, Home, health coaching, Maps background, "
                    + "iCloud/iMessage sync, ads and recommendations, telemetry, accessory firmware, OTA",
                labels: base,
            ),
            Group(
                name: "app_store", byDefault: true,
                summary: "App Store and iTunes Store daemons, off with the store apps; appstorecomponentsd is in base",
                labels: ["com.apple.appstored", "com.apple.itunesstored"],
            ),
            Group(
                name: "signin_followup", byDefault: true,
                summary: "Sign-in follow-up and Apple Account setup prompts; apply after first-boot work has settled",
                labels: ["com.apple.appleidsetupd", "com.apple.followupd"],
            ),
            Group(
                name: "accounts", byDefault: false,
                summary: "Apple Account daemons; with these off the guest cannot sign in to an Apple Account",
                labels: ["com.apple.akd", "com.apple.amsaccountsd", "com.apple.appleaccountd"],
            ),
        ]
    }

    static let groups27 = catalog(base: base27)

    static let base27: [String] = [
        "com.apple.CallHistorySyncHelper",
        "com.apple.Maps.mapspushd",
        "com.apple.Maps.mapssyncd",
        "com.apple.OTACrashCopier",
        "com.apple.OTATaskingAgent",
        "com.apple.PerfPowerServicesExtended",
        "com.apple.PowerUIAgent",
        "com.apple.SafariBookmarksSyncAgent",
        "com.apple.SensorKitALSHelper",
        "com.apple.SiriTTSTrainingAgent",
        "com.apple.StatusKitAgent",
        "com.apple.ThreadCommissionerService",
        "com.apple.WirelessRadioManager",
        "com.apple.absd",
        "com.apple.accessibility.heard",
        "com.apple.accessoryupdaterd",
        "com.apple.adid",
        "com.apple.amsengagementd",
        "com.apple.analyticsagent",
        "com.apple.analyticsd",
        "com.apple.ap.adprivacyd",
        "com.apple.ap.promotedcontentd",
        "com.apple.appstorecomponentsd",
        "com.apple.askpermissiond",
        "com.apple.assistant_cdmd",
        "com.apple.assistant_service",
        "com.apple.assistantd",
        "com.apple.audioanalyticsd",
        "com.apple.batteryintelligenced",
        "com.apple.biomesyncd",
        "com.apple.bookassetd",
        "com.apple.callintelligenced",
        "com.apple.carkitd",
        "com.apple.cdpd",
        "com.apple.cloudtelemetryd",
        "com.apple.cmfsyncagent",
        "com.apple.coreidvd",
        "com.apple.corespeechd",
        "com.apple.diagnosticextensionsd",
        "com.apple.diagnosticspushd",
        "com.apple.duetexpertd",
        "com.apple.ecosystemanalyticsd",
        "com.apple.email.maild",
        "com.apple.eyereliefd",
        "com.apple.familycircled",
        "com.apple.findmy.findmybeaconingd",
        "com.apple.findmy.findmylocated",
        "com.apple.finhealthd",
        "com.apple.fitnesscoachingd",
        "com.apple.fitnessintelligenced",
        "com.apple.gamed",
        "com.apple.geoanalyticsd",
        "com.apple.hangtelemetryd",
        "com.apple.homed",
        "com.apple.homeeventsd",
        "com.apple.hybridsearchd",
        "com.apple.icloud.findmydeviced",
        "com.apple.icloud.fmflocatord",
        "com.apple.icloud.searchpartyd",
        "com.apple.icloudmailagent",
        "com.apple.identityservicesd",
        "com.apple.imagent",
        "com.apple.imcore.imtransferagent",
        "com.apple.ind",
        "com.apple.inputanalyticsd",
        "com.apple.intelligencecontextd",
        "com.apple.intelligenceflowd",
        "com.apple.intelligenceplatformd",
        "com.apple.intelligencetasksd",
        "com.apple.itunescloudd",
        "com.apple.jetpackassetd",
        "com.apple.knowledgeconstructiond",
        "com.apple.libsqlite3.dbtelemetryd",
        "com.apple.maps.destinationd",
        "com.apple.mediaanalysisd",
        "com.apple.mediaanalysisd.service",
        "com.apple.milod",
        "com.apple.mobile.softwareupdated",
        "com.apple.modelmanagerd",
        "com.apple.nanobackupd",
        "com.apple.nanoprefsyncd.2",
        "com.apple.nanotimekitcompaniond",
        "com.apple.navd",
        "com.apple.ndoagent",
        "com.apple.nearbyd",
        "com.apple.nfcd",
        "com.apple.ospredictiond",
        "com.apple.parsec-fbf",
        "com.apple.peopled",
        "com.apple.perfpowermetricd",
        "com.apple.photoanalysisd",
        "com.apple.photosface",
        "com.apple.powerexperienced",
        "com.apple.remindd",
        "com.apple.replicatord",
        "com.apple.routined",
        "com.apple.rtcreportingd",
        "com.apple.safetyalertsd",
        "com.apple.seld",
        "com.apple.sensorkitd",
        "com.apple.servicesintelligenced",
        "com.apple.seserviced",
        "com.apple.siri.sirireaderd",
        "com.apple.siriinferenced",
        "com.apple.siriknowledged",
        "com.apple.sociallayerd",
        "com.apple.softposreaderd",
        "com.apple.softwareupdateservicesd",
        "com.apple.speechmaintenanced",
        "com.apple.spotlightknowledged",
        "com.apple.spotlightknowledged.updater",
        "com.apple.symptomsd-diag",
        "com.apple.syncdefaultsd",
        "com.apple.systemvoiceassistant",
        "com.apple.terminusd",
        "com.apple.textunderstandingd",
        "com.apple.tipsd",
        "com.apple.triald",
        "com.apple.uarpassetmanagerd",
        "com.apple.uarpd",
        "com.apple.uarphidd",
        "com.apple.uarppersonalizationd",
        "com.apple.usbctelemetryd",
        "com.apple.videosubscriptionsd",
        "com.apple.visioncompaniond",
        "com.apple.visualintelligenced",
        "com.apple.voicebankingd",
        "com.apple.voicemail.vmd",
        "com.apple.watchlistd",
        "com.apple.watchpresenced",
        "com.apple.weatherd",
        "com.apple.wifianalyticsd",
        "com.apple.wirelessinsightsd",
    ]

    static let groups26 = catalog(base: base26)

    static let base26: [String] = base27.filter { !notLoadedOn26.contains($0) }

    static let notLoadedOn26: Set<String> = [
        "com.apple.cloudtelemetryd", "com.apple.hybridsearchd", "com.apple.libsqlite3.dbtelemetryd",
        "com.apple.speechmaintenanced", "com.apple.visualintelligenced",
        "com.apple.safetyalertsd",
    ]

    static let neverDisable: Set<String> = [
        "com.apple.sleepd",
        "com.apple.generativeexperiencesd",
        "com.apple.CommCenter", "com.apple.CommCenterMobileHelper", "com.apple.CommCenterRootHelper",
        "com.apple.cloudd",
        "com.apple.nanoregistryd", "com.apple.nanoregistrylaunchd",
        "com.apple.mobileassetd", "com.apple.storekitd",
        "com.vphone.vphoned",
        "com.apple.SpringBoard", "com.apple.backboardd", "com.apple.runningboardd",
        "com.apple.lsd", "com.apple.lsd.system",
        "com.apple.containermanagerd", "com.apple.containermanagerd.system",
        "com.apple.mobile.installd", "com.apple.misagent", "com.apple.mobile.lockdown",
        "com.apple.remoted", "com.apple.security.cryptexd", "com.apple.dt.remotepairingdeviced",
        "com.apple.avconferenced", "com.apple.diskimagesiod", "com.apple.diskimagesiod.ram",
        "com.apple.locationd", "com.apple.bluetoothd",
        "com.apple.pasteboard.pasted", "com.apple.powerd", "com.apple.MobileFileIntegrity",
        "com.apple.managedconfiguration.profiled", "com.apple.mobile.keybagd",
        "com.apple.cfprefsd.xpc.daemon", "com.apple.cfprefsd.xpc.daemon.system",
        "com.apple.notifyd", "com.apple.mDNSResponder.reloaded", "com.apple.mDNSResponderHelper.reloaded",
        "com.apple.configd", "com.apple.timed", "com.apple.tzlinkd", "com.apple.securityd",
        "com.apple.logd", "com.apple.logd_helper", "com.apple.diagnosticd",
        "com.apple.ReportCrash", "com.apple.osanalytics.osanalyticshelper",
        "com.apple.audiomxd", "com.apple.mediaplaybackd", "com.apple.mediaremoted", "com.apple.cameracaptured",
        "com.apple.mobileactivationd",
        "com.apple.siriactionsd",
        "com.apple.passd", "com.apple.financed",
    ]

    enum Failure: Error, Equatable, CustomStringConvertible {
        case unknownProfile(String)
        case unsupported(iosMajor: Int)
        case unknownGroup(String)
        case invalidLabel(String)

        var description: String {
            switch self {
            case let .unknownProfile(name):
                "profile must be \(GuestServiceProfile.trimmed) or \(GuestServiceProfile.none), not \(name)"
            case let .unsupported(major):
                "No trimmed service list for iOS \(major); lists exist for iOS "
                    + GuestServiceProfile.supportedMajors.map(String.init).joined(separator: ", ")
            case let .unknownGroup(name):
                "Unknown service group \(name)"
            case let .invalidLabel(label):
                "invalid service label \(label)"
            }
        }
    }

    static let labelPattern = "^[A-Za-z0-9][A-Za-z0-9._:\\[\\]-]{0,200}$"

    static func isValidLabel(_ label: String) -> Bool {
        label.range(of: labelPattern, options: .regularExpression) != nil
    }

    struct Selection: Equatable, Sendable {
        var groups: [String] = []
        var labels: [String] = []
        var allowed: [String] = []
        var refused: [String] = []
        var extra: [String] = []
    }

    static func select(
        profile: String,
        iosMajor: Int,
        extraGroups: [String] = [],
        allow: [String] = [],
        disable: [String] = []
    ) throws -> Selection {
        for label in disable where !isValidLabel(label) {
            throw Failure.invalidLabel(label)
        }
        switch profile {
        case none:
            return Selection()
        case trimmed:
            break
        default:
            throw Failure.unknownProfile(profile)
        }
        guard let catalog = groups(iosMajor: iosMajor) else {
            throw Failure.unsupported(iosMajor: iosMajor)
        }
        for name in extraGroups where !catalog.contains(where: { $0.name == name }) {
            throw Failure.unknownGroup(name)
        }
        let chosen = catalog.filter { $0.byDefault || extraGroups.contains($0.name) }
        let wanted = Set(chosen.flatMap(\.labels))
        let kept = Set(allow)
        let requested = Set(disable)
        let added = requested.subtracting(wanted).subtracting(kept).subtracting(neverDisable)
        return Selection(
            groups: chosen.map(\.name),
            labels: wanted.subtracting(kept).subtracting(neverDisable).union(added).sorted(),
            allowed: wanted.intersection(kept).sorted(),
            refused: wanted.union(requested).intersection(neverDisable).subtracting(kept).sorted(),
            extra: added.sorted(),
        )
    }

    struct Skip: Equatable, Sendable {
        let label: String
        let reason: String
    }

    struct Change: Equatable, Sendable {
        var disable: [String] = []
        var enable: [String] = []
        var keep: [String] = []
        var skipped: [Skip] = []
    }

    static let disabledElsewhere = "already disabled, not by the profile"
    static let neverDisabledReason = "never disabled"
    static let enabledElsewhere = "already enabled again"

    static func reconcile(target: [String], owned: [String], overrides: [String: Bool]) -> Change {
        var change = Change()
        let ownedSet = Set(owned)
        let targetSet = Set(target)
        for label in targetSet.sorted() {
            if neverDisable.contains(label) {
                change.skipped.append(Skip(label: label, reason: neverDisabledReason))
            } else if overrides[label] == true {
                if ownedSet.contains(label) {
                    change.keep.append(label)
                } else {
                    change.skipped.append(Skip(label: label, reason: disabledElsewhere))
                }
            } else {
                change.disable.append(label)
            }
        }
        for label in ownedSet.subtracting(targetSet).sorted() {
            if overrides[label] == true {
                change.enable.append(label)
            } else {
                change.skipped.append(Skip(label: label, reason: enabledElsewhere))
            }
        }
        return change
    }

    static func owned(after change: Change, failedDisable: Set<String>, failedEnable: Set<String>) -> [String] {
        (change.keep + change.disable.filter { !failedDisable.contains($0) }
            + change.enable.filter { failedEnable.contains($0) }).sorted()
    }

    struct Record: Equatable, Sendable {
        var profile: String
        var listVersion: Int
        var iosMajor: Int
        var groups: [String]
        var allow: [String]
        var extra: [String]
        var labels: [String]
        var updated: Date

        init(
            profile: String,
            listVersion: Int,
            iosMajor: Int,
            groups: [String],
            allow: [String],
            extra: [String] = [],
            labels: [String],
            updated: Date
        ) {
            self.profile = profile
            self.listVersion = listVersion
            self.iosMajor = iosMajor
            self.groups = groups
            self.allow = allow
            self.extra = extra
            self.labels = labels
            self.updated = updated
        }

        init?(propertyList: Any) {
            guard let plist = propertyList as? [String: Any],
                  let profile = plist["Profile"] as? String,
                  let labels = plist["Labels"] as? [String]
            else { return nil }
            self.profile = profile
            listVersion = (plist["ListVersion"] as? NSNumber)?.intValue ?? 0
            iosMajor = (plist["iOSMajor"] as? NSNumber)?.intValue ?? 0
            groups = plist["Groups"] as? [String] ?? []
            allow = plist["Allow"] as? [String] ?? []
            extra = plist["Extra"] as? [String] ?? []
            self.labels = labels
            updated = plist["Updated"] as? Date ?? Date(timeIntervalSince1970: 0)
        }

        var propertyList: [String: Any] {
            [
                "Profile": profile, "ListVersion": listVersion, "iOSMajor": iosMajor,
                "Groups": groups, "Allow": allow, "Extra": extra, "Labels": labels, "Updated": updated,
            ]
        }

        var json: [String: Any] {
            [
                "profile": profile, "list_version": listVersion, "ios_major": iosMajor,
                "groups": groups, "allow": allow, "extra": extra, "labels": labels,
                "updated": ISO8601DateFormatter().string(from: updated),
            ]
        }
    }

    static func readRecord(at path: String = recordPath) -> Record? {
        guard let data = FileManager.default.contents(atPath: path),
              let plist = try? PropertyListSerialization.propertyList(from: data, format: nil)
        else { return nil }
        return Record(propertyList: plist)
    }

    static func writeRecord(_ record: Record, to path: String = recordPath) throws {
        let directory = (path as NSString).deletingLastPathComponent
        try FileManager.default.createDirectory(
            atPath: directory, withIntermediateDirectories: true, attributes: [.posixPermissions: 0o755],
        )
        let data = try PropertyListSerialization.data(fromPropertyList: record.propertyList, format: .xml, options: 0)
        try data.write(to: URL(fileURLWithPath: path), options: .atomic)
    }
}
