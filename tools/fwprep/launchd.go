// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"flag"
	"fmt"
	"maps"
	"os"
	"path/filepath"
	"reflect"
	"strings"
	"syscall"

	"github.com/blacktop/go-plist"
)

const launchdPruneVersion = "p1-2-v45\n"

const callServicesLabel = "com.apple.telephonyutilities.callservicesd"

const (
	appCryptexPrefix   = "/System/Cryptexes/App/"
	appCryptexSentinel = "private/preboot/Cryptexes/App/usr/libexec/AuthenticationServicesAgent"
)

var launchdDisabledLabels = []string{
	"com.apple.fairplayd.H2",
	"com.apple.fairplayd.T2",
	"com.apple.fairplayd.A2",
	"com.apple.lskdd",
	"com.apple.watchdogd",
	"com.apple.DumpPanic",
	"com.apple.dt.remotepairingdeviced",

	"com.apple.nanoprefsyncd.2",
	"com.apple.wcd",
	"com.apple.pairedsyncd",
	"com.apple.bulletindistributord",
	"com.apple.brook.brookcompaniond",
	"com.apple.nanophone",
	"com.apple.magicswitchd.companion",
	"com.apple.companioninferenceserviced",
	"com.apple.replicatord",
	"com.apple.nanotimekitcompaniond",
	"com.apple.watchpresenced",
	"com.apple.visioncompaniond",
	"com.apple.companionappd",

	"com.apple.accessibility.heard",

	"com.apple.iomfb_bics_daemon",
	"com.apple.iomfb_fdr_loader",
	"com.apple.mtmergeprops",
	"com.apple.batterytrapd",
	"com.apple.peakpowermanagerd",
	"com.apple.accessoryupdaterd",
	"com.apple.driverkitd",
	"com.apple.appleh13camerad",
	"com.apple.dietappleh13camerad",
	"com.apple.uarpassetmanagerd",
	"com.apple.uarpd",
	"com.apple.uarphidd",
	"com.apple.uarppersonalizationd",
	"com.apple.usbsmartcardreaderd",
	"com.apple.retimerd",
	"com.apple.ioupsd",
	"com.apple.wifiFirmwareLoader",
	"com.apple.corerepaird",
	"com.apple.sensorkitd",
	"com.apple.SensorKitALSHelper",
	"com.apple.facemetricsd",
	"com.apple.nearbyd",
	"com.apple.wirelessinsightsd",
	"com.apple.caraccessoryd",
	"com.apple.dockaccessoryd",
	"com.apple.nfcd",

	"com.apple.OTACrashCopier",
	"com.apple.OTATaskingAgent",
	"com.apple.mobile.softwareupdated",
	"com.apple.DumpBasebandCrash",
	"com.apple.terminusd",

	"com.apple.osanalytics.osanalyticshelper.agent",
	"com.apple.analyticsagent",
	"com.apple.audioanalyticsd",
	"com.apple.ecosystemanalyticsd",
	"com.apple.geoanalyticsd",
	"com.apple.inputanalyticsd",
	"com.apple.wifianalyticsd",
	"com.apple.cloudtelemetryd",
	"com.apple.hangtelemetryd",
	"com.apple.libsqlite3.dbtelemetryd",
	"com.apple.usbctelemetryd",
	"com.apple.rtcreportingd",
	"com.apple.diagnosticspushd",
	"com.apple.logd_reporter",
	"com.apple.signpost.signpost_reporter",
	"com.apple.systemstats.microstackshot_periodic",
	"com.apple.nand.aspcarry",
	"com.apple.proactiveeventtrackerd",
	"com.apple.Maps.geocorrectiond",
	"com.apple.ap.adprivacyd",

	"com.apple.contextstored",
	"com.apple.coreduetd",
	"com.apple.suggestd",
	"com.apple.siriknowledged",
	"com.apple.modelcatalogd",
	"com.apple.modelmanagerd",
	"com.apple.visualintelligenced",
	"com.apple.intelligenceflowd",
	"com.apple.intelligencecontextd",
	"com.apple.intelligenceplatformd",
	"com.apple.intelligencetasksd",
	"com.apple.callintelligenced",
	"com.apple.fitnessintelligenced",
	"com.apple.servicesintelligenced",
	"com.apple.spotlightknowledged",
	"com.apple.spotlightknowledged.updater",
	"com.apple.parsecd",
	"com.apple.triald",
	"com.apple.fitcore.session",
	"com.apple.activityawardsd",
	"com.apple.activitysharingd",

	"com.apple.ThreadCommissionerService",

	"com.apple.ospredictiond",
	"com.apple.milod",

	"com.apple.CommCenter",
	"com.apple.CommCenterMobileHelper",
	"com.apple.callverificationd",
	"com.apple.voicemail.vmd",
	"com.apple.safetyalertsd",
	"com.apple.sosd",
	"com.apple.communicationtrustd",
	"com.apple.transparencyd",
	"com.apple.sociallayerd",
	"com.apple.cmfsyncagent",

	"com.apple.backupd",
	"com.apple.ind",
	"com.apple.ndoagent",
	"com.apple.devicecheckd",
	"com.apple.amsengagementd",
	"com.apple.watchlistd",
	"com.apple.sportsd",
	"com.apple.itunescloudd",
	"com.apple.icloudmailagent",
	"com.apple.atc",
	"com.apple.biomesyncd",
	"com.apple.videosubscriptionsd",
	"com.apple.gamed",
	"com.apple.seserviced",
	"com.apple.frauddefensed",

	"com.apple.routined",
	"com.apple.Maps.mapspushd",
	"com.apple.findmy.findmybeaconingd",
	"com.apple.icloud.fmflocatord",
	"com.apple.pipelined",

	"com.apple.ScreenTimeSettingsAgent",
	"com.apple.UsageTrackingAgent",
	"com.apple.FamilyControlsAgent",
	"com.apple.ManagedSettingsAgent",
	"com.apple.familycircled",
	"com.apple.askpermissiond",
	"com.apple.appmanagedfeaturesd",

	"com.apple.cloudpaird",
	"com.apple.coreservices.useractivityd",
	"com.apple.carkitd",
	"com.apple.bluetoothuserd",
	"com.apple.wifip2pd",
	"com.apple.MobileInternetSharing",
	"com.apple.analyticsd",
	"com.apple.privacyaccountingd",
	"com.apple.batteryintelligenced",
	"com.apple.powerexperienced",
	"com.apple.remoted",
	"com.apple.centaurid",
	"com.apple.networkserviceproxy",
	"com.apple.symptomsd",
	"com.apple.symptomsd-diag",
	"com.apple.symptomsd-darwin",
	"com.apple.symptomsd.distributed",
	"com.apple.symptomsd.helper",
	"com.apple.pfd",

	"com.apple.AccessibilityUIServer",
	"com.apple.accessibility.axassetsd",
	"com.apple.corespotlightservice",
	"com.apple.fileindexerd",
	"com.apple.siriappintentsd",
	"com.apple.remoteappintentsd",
	"com.apple.contacts.postersyncd",
	"com.apple.contacts.donation-agent",
	"com.apple.assetsd.nebulad",
}

var accountServiceLabels = []string{
	"com.apple.cloudd",
	"com.apple.apsd",
	"com.apple.appleaccountd",
	"com.apple.appleidsetupd",
	"com.apple.akd",
	"com.apple.cdpd",
	"com.apple.followupd",
	"com.apple.adid",
	"com.apple.ctkd",
	"com.apple.identityservicesd",
	"com.apple.imagent",
	"com.apple.syncdefaultsd",
	"com.apple.findmy.findmylocated",
	"com.apple.icloud.findmydeviced",
	"com.apple.icloud.searchpartyd",
}

var launchdReenabledLabels = append([]string{
	callServicesLabel,
	"com.apple.StatusKitAgent",
	"com.apple.osanalytics.osanalyticshelper",
	"com.apple.fitcore",
	"com.apple.passd",
	"com.apple.gamepolicyd",
	"com.apple.deviceaccessd",
	"com.apple.healthd",
	"com.apple.accessoryd",
	"com.apple.biomed",
	"com.apple.searchd",
	"com.apple.spotlight.IndexAgent",
	"com.apple.homed",
	"com.apple.rapportd",
	"com.apple.videocodecd",
	"com.apple.nanoregistryd",
	"com.apple.nanoregistrylaunchd",
	"com.apple.dasd",
	"com.apple.assistantd",
	"com.apple.chronod",
	"com.apple.locationd",
	"com.apple.mobile.lockdown",
	"com.apple.sharingd",
	"com.apple.donotdisturbd",
	"com.apple.liveactivitiesd",
	"com.apple.corespeechd",
	"com.apple.sirittsd",
	"com.apple.mediaanalysisd",
	"com.apple.photoanalysisd",
	"com.apple.siriactionsd",
	"com.apple.linkd",
	"com.apple.intelligentroutingd",
	"com.apple.generativeexperiencesd",
	"com.apple.amsaccountsd",
	"com.apple.appstored",
	"com.apple.itunesstored",
	"com.apple.jetpackassetd",
	"com.apple.duetexpertd",
	"com.apple.mobileassetd",
	"com.apple.bookassetd",
	"com.apple.financed",
	"com.apple.ScreenTimeAgent",
	"com.apple.dmd",
	"com.apple.deviceconfigurationd",
	"com.apple.DeviceConfigurationAgent",
}, accountServiceLabels...)

var launchdDisabledAppExtensions = []string{}

var launchdEagerLabels = map[string]bool{
	"com.apple.chronod": true,
}

var launchdStartupLabels = map[string]bool{
	"com.apple.remindd":      true,
	"com.apple.mobiletimerd": true,
}

var launchdCoreKeepLabels = map[string]bool{
	"com.apple.SpringBoard":                    true,
	"com.apple.backboardd":                     true,
	"com.apple.runningboardd":                  true,
	"com.apple.logd":                           true,
	"com.apple.UserEventAgent-System":          true,
	"com.apple.containermanagerd":              true,
	"com.apple.configd":                        true,
	"com.apple.distnoted.xpc.daemon":           true,
	"com.apple.fseventsd":                      true,
	"com.apple.mobile.keybagd":                 true,
	"com.apple.mobile.usermanagerd":            true,
	"com.apple.MobileFileIntegrity":            true,
	"com.apple.powerd":                         true,
	"com.apple.powerexceptionsd":               true,
	"com.apple.timed":                          true,
	"com.apple.syslogd":                        true,
	"com.apple.securityd":                      true,
	"com.apple.tccd":                           true,
	"com.apple.trustd":                         true,
	"com.apple.notifyd":                        true,
	"com.apple.cfprefsd.xpc.daemon.system":     true,
	"com.apple.lsd":                            true,
	"com.apple.mDNSResponder.reloaded":         true,
	"com.apple.audiomxd":                       true,
	"com.apple.iconservices.iconservicesagent": true,
	"com.apple.pluginkit.pkd":                  true,
	"com.apple.fonts.fontservicesd":            true,
	"com.apple.filesystems.apfs_iosd":          true,
	"com.apple.ClarityBoard":                   true,
	"com.apple.checkerboard":                   true,
	"com.apple.devicerecoveryassistant":        true,
	"com.apple.dhcp6d":                         true,
	"com.apple.sntpd":                          true,
	"com.apple.bluetoothd":                     true,
	"com.apple.wifid":                          true,
	"com.apple.WirelessRadioManager":           true,
	"com.apple.PerfPowerServices":              true,
	"com.apple.seld":                           true,
	"com.apple.aonsensed":                      true,
	"dev.idroid.installd":                      true,
}

const launchdCacheSumFile = ".launchd.sha256"

func launchdChecksum(raw []byte) string {
	sum := sha256.Sum256(raw)
	return hex.EncodeToString(sum[:]) + "\n"
}

func writeLaunchdCache(cachePath string, out []byte) error {
	if err := writeFileAtomic(cachePath, out); err != nil {
		return fmt.Errorf("write launchd.plist: %w", err)
	}
	_ = writeFileAtomic(filepath.Join(filepath.Dir(cachePath), launchdCacheSumFile), []byte(launchdChecksum(out)))
	return nil
}

func validBinaryPlist(path string) bool {
	raw, err := os.ReadFile(path)
	if err != nil || len(raw) < 8 || string(raw[:8]) != "bplist00" {
		return false
	}
	useSum := filepath.Base(path) == "launchd.plist"
	var sumPath, got string
	if useSum {
		sumPath = filepath.Join(filepath.Dir(path), launchdCacheSumFile)
		got = launchdChecksum(raw)
		if want, err := os.ReadFile(sumPath); err == nil && string(want) == got {
			return true
		}
	}
	var doc map[string]any
	if _, err := plist.Unmarshal(raw, &doc); err != nil {
		return false
	}
	if useSum {
		_ = writeFileAtomic(sumPath, []byte(got))
	}
	return true
}

func hasNativeJobs(jobs map[string]any) bool {
	for key, raw := range jobs {
		if _, ok := raw.(map[string]any); ok && !strings.HasPrefix(key, "/System/Library/LaunchDaemons/dev.idroid.") {
			return true
		}
	}
	return false
}

func binaryLaunchdJobs(path string) (map[string]any, bool) {
	raw, err := os.ReadFile(path)
	if err != nil || len(raw) < 8 || string(raw[:8]) != "bplist00" {
		return nil, false
	}
	var doc map[string]any
	if _, err := plist.Unmarshal(raw, &doc); err != nil {
		return nil, false
	}
	jobs, ok := doc["LaunchDaemons"].(map[string]any)
	return jobs, ok
}

func hasAppCryptex(root string) bool {
	_, err := os.Stat(filepath.Join(root, appCryptexSentinel))
	return err == nil
}

func launchdPruneStamp(root string) string {
	if isVision(root) {
		return strings.TrimSpace(launchdPruneVersion) + "-vision2\n"
	}
	if isTV(root) {
		return strings.TrimSpace(launchdPruneVersion) + "-tv1\n"
	}
	if isWatch(root) {
		return strings.TrimSpace(launchdPruneVersion) + "-watch1\n"
	}
	if !hasAppCryptex(root) {
		return strings.TrimSuffix(launchdPruneVersion, "\n") + "-noapp\n"
	}
	return launchdPruneVersion
}

func jobProgram(job map[string]any) string {
	if p, ok := job["Program"].(string); ok && p != "" {
		return p
	}
	switch args := job["ProgramArguments"].(type) {
	case []any:
		if len(args) > 0 {
			if p, ok := args[0].(string); ok {
				return p
			}
		}
	case []string:
		if len(args) > 0 {
			return args[0]
		}
	}
	return ""
}

func pruneLaunchdCache(root string) error {
	xpcDir := filepath.Join(root, "System/Library/xpc")
	cachePath := filepath.Join(xpcDir, "launchd.plist")
	origPath := cachePath + ".orig"
	stampPath := filepath.Join(xpcDir, ".launchd.pruned")

	_, cacheErr := os.Stat(cachePath)
	_, origErr := os.Stat(origPath)
	if os.IsNotExist(cacheErr) && os.IsNotExist(origErr) {
		return nil
	}
	var raw []byte
	var doc map[string]any
	stamp, stampErr := os.ReadFile(stampPath)
	if stampErr != nil && !os.IsNotExist(stampErr) {
		return fmt.Errorf("read .launchd.pruned: %w", stampErr)
	}
	watch := isWatch(root)
	vision := isVision(root)
	appCryptex := watch || hasAppCryptex(root)
	wantStamp := launchdPruneStamp(root)
	current := stampErr == nil && string(stamp) == wantStamp
	if origErr == nil {
		if current {
			if jobs, ok := binaryLaunchdJobs(cachePath); ok && (watch || hasNativeJobs(jobs)) {
				return nil
			}
		}
		var err error
		raw, err = os.ReadFile(origPath)
		if err != nil {
			return fmt.Errorf("read launchd.plist.orig: %w", err)
		}
		if _, err := plist.Unmarshal(raw, &doc); err != nil {
			return fmt.Errorf("unmarshal launchd.plist.orig: %w", err)
		}
		jobs, ok := doc["LaunchDaemons"].(map[string]any)
		if !ok || (!watch && !hasNativeJobs(jobs)) {
			return fmt.Errorf("launchd.plist.orig has no usable LaunchDaemons; restore the matching firmware's original and retry")
		}
	} else if os.IsNotExist(origErr) {
		if cacheErr != nil {
			return cacheErr
		}
		var err error
		raw, err = os.ReadFile(cachePath)
		if err != nil {
			return fmt.Errorf("read launchd.plist: %w", err)
		}
		if _, err := plist.Unmarshal(raw, &doc); err != nil {
			return fmt.Errorf("unmarshal launchd.plist: %w", err)
		}
		_, ok := doc["LaunchDaemons"].(map[string]any)
		if !ok {
			return fmt.Errorf("launchd.plist has no LaunchDaemons dictionary")
		}
		if stampErr == nil {
			return fmt.Errorf("launchd.plist.orig is missing; restore the matching firmware's original and retry")
		}
		if err := writeFileAtomic(origPath, raw); err != nil {
			return fmt.Errorf("backup launchd.plist: %w", err)
		}
	} else {
		return origErr
	}

	tv := isTV(root)
	pruneSystemJobs(doc, watch, appCryptex, tv, vision)
	if jobs, ok := doc["LaunchDaemons"].(map[string]any); origErr == nil && !watch && (!ok || !hasNativeJobs(jobs)) {
		return fmt.Errorf("launchd.plist.orig has no usable LaunchDaemons after pruning; restore the matching firmware's original and retry")
	}
	if lds, ok := doc["LaunchDaemons"].(map[string]any); ok && !watch && !vision {
		ownJobs(root, lds)
	}

	out, err := plist.Marshal(doc, plist.BinaryFormat)
	if err != nil {
		return fmt.Errorf("marshal launchd.plist: %w", err)
	}
	if err := writeLaunchdCache(cachePath, out); err != nil {
		return err
	}
	if !watch && !vision {
		if st, err := os.Stat(cachePath); err == nil {
			_ = writeFileAtomic(filepath.Join(xpcDir, ".launchd.own"), []byte(ownJobsStamp(root, st)))
		}
	}
	return writeFileAtomic(stampPath, []byte(wantStamp))
}

var watchKeepLabels = map[string]bool{
	"com.apple.Carousel": true,
}
var watchOwnLabels = map[string]bool{
	"com.apple.nanoprefsyncd.2":            true,
	"com.apple.wcd":                        true,
	"com.apple.pairedsyncd":                true,
	"com.apple.bulletindistributord":       true,
	"com.apple.nanophone":                  true,
	"com.apple.companioninferenceserviced": true,
	"com.apple.nanotimekitcompaniond":      true,
	"com.apple.watchpresenced":             true,
}

var watchDisabledLabels = []string{
	callServicesLabel,
	"com.apple.deviceconfigurationd",
	"com.apple.DeviceConfigurationAgent",
	"com.apple.accessoryd",
	"com.apple.biomed",
	"com.apple.searchd",
	"com.apple.spotlight.IndexAgent",
	"com.apple.homed",
	"com.apple.rapportd",
	"com.apple.locationd",
	"com.apple.passd",
	"com.apple.fitcore",
	"com.apple.osanalytics.osanalyticshelper",
	"com.apple.StatusKitAgent",
}

func productName(root string) string {
	b, err := os.ReadFile(filepath.Join(root, "System/Library/CoreServices/SystemVersion.plist"))
	if err != nil {
		return ""
	}
	var sv struct{ ProductName string }
	if _, err := plist.Unmarshal(b, &sv); err != nil {
		return ""
	}
	return sv.ProductName
}

func isWatch(root string) bool { return productName(root) == "Watch OS" }

func isTV(root string) bool { return productName(root) == "Apple TVOS" }

func isVision(root string) bool { return productName(root) == "xrOS" }

func isMac(root string) bool { return productName(root) == "macOS" }

func disabledLabels(watch bool) []string {
	if !watch {
		return launchdDisabledLabels
	}
	var out []string
	for _, l := range launchdDisabledLabels {
		if !watchOwnLabels[l] {
			out = append(out, l)
		}
	}
	out = append(out, watchDisabledLabels...)
	return append(out, accountServiceLabels...)
}

func pruneLaunchdDoc(doc map[string]any) { pruneLaunchdDocWith(doc, false, true, false) }

func pruneLaunchdDocFor(doc map[string]any, watch bool) { pruneLaunchdDocWith(doc, watch, true, false) }

func pruneLaunchdDocWith(doc map[string]any, watch, appCryptex, tv bool) {
	pruneSystemJobs(doc, watch, appCryptex, tv, false)
}

func pruneSystemJobs(doc map[string]any, watch, appCryptex, tv, vision bool) {
	if lds, ok := doc["LaunchDaemons"].(map[string]any); ok {
		disabled := map[string]bool{}
		for _, l := range systemDisabledLabels(watch, tv, vision) {
			disabled[l] = true
		}
		for key, rawJob := range lds {
			job, ok := rawJob.(map[string]any)
			if !ok {
				continue
			}
			label, _ := job["Label"].(string)
			if vision {
				if visionUIJob(label) {
					continue
				}
				if disabled[label] && !launchdCoreKeepLabels[label] {
					delete(lds, key)
					continue
				}
			}
			if launchdCoreKeepLabels[label] || launchdEagerLabels[label] || (watch && watchKeepLabels[label]) || (tv && (label == "com.apple.PineBoard" || label == "com.apple.BreadBoard")) {
				continue
			}
			if disabled[label] || (!watch && !appCryptex && strings.HasPrefix(jobProgram(job), appCryptexPrefix)) {
				delete(lds, key)
				continue
			}
			if watch || !launchdStartupLabels[label] {
				delete(job, "RunAtLoad")
			}
			delete(job, "KeepAlive")
			if watch || (label != "com.apple.weatherd" && label != "com.apple.osanalytics.osanalyticshelper") {
				delete(job, "LaunchEvents")
			}
			if label == "com.apple.spaceattributiond" {
				delete(job, "_LimitLoadToDeviceTree")
			}
			if label == callServicesLabel {
				services, _ := job["MachServices"].(map[string]any)
				maps.DeleteFunc(services, func(name string, _ any) bool {
					return name != "com.apple.callkit.callcontrollerhost" && name != "com.apple.callkit.callsourcehost"
				})
			}
			if services, ok := job["MachServices"].(map[string]any); ok && label == "com.apple.fitcore" {
				delete(services, "com.apple.aps.seymour")
			}
		}
	}
	if appex, ok := doc["AppExtensions"].(map[string]any); ok {
		for _, key := range launchdDisabledAppExtensions {
			delete(appex, key)
		}
	}
}

const daemonJobKey = "/System/Library/LaunchDaemons/dev.idroid.daemon.plist"
const installerJobKey = "/System/Library/LaunchDaemons/dev.idroid.installd.plist"
const dnsJobKey = "/System/Library/LaunchDaemons/dev.idroid.dns.plist"
const locationJobKey = "/System/Library/LaunchDaemons/dev.idroid.location.plist"
const cellularJobKey = "/System/Library/LaunchDaemons/dev.idroid.cellular.plist"
const mdnsJobKey = "/System/Library/LaunchDaemons/com.apple.mDNSResponder.plist"

func daemonJob(takeDnssd bool) map[string]any {
	job := map[string]any{
		"Label":            "dev.idroid.daemon",
		"ProgramArguments": []any{"/usr/libexec/idroid-daemon"},
		"UserName":         "root",
		"RunAtLoad":        true,
		"KeepAlive":        true,
		"ProcessType":      "Background",
	}
	if takeDnssd {
		job["MachServices"] = map[string]any{"com.apple.dnssd.service": true}
	}
	return job
}

func installerJob() map[string]any {
	return map[string]any{
		"Label":            "dev.idroid.installd",
		"ProgramArguments": []any{"/usr/libexec/idroid-installd"},
		"UserName":         "root",
		"RunAtLoad":        true,
		"KeepAlive":        true,
		"ProcessType":      "Background",
	}
}

func locationJob() map[string]any {
	return map[string]any{
		"Label":            "dev.idroid.location",
		"ProgramArguments": []any{"/usr/libexec/idroid-location"},
		"UserName":         "root",
		"RunAtLoad":        true,
		"KeepAlive":        map[string]any{"SuccessfulExit": false},
		"ProcessType":      "Background",
	}
}

func cellularJob() map[string]any {
	return map[string]any{
		"Label":            "dev.idroid.cellular",
		"ProgramArguments": []any{"/usr/libexec/idroid-cellular"},
		"UserName":         "root",
		"RunAtLoad":        true,
		"KeepAlive":        map[string]any{"SuccessfulExit": false},
		"ProcessType":      "Background",
	}
}

const ownJobsStampVersion = "own-v4"

func ownJobsStamp(root string, st os.FileInfo) string {
	_, daemonErr := os.Stat(filepath.Join(root, "usr/libexec/idroid-daemon"))
	_, instErr := os.Stat(filepath.Join(root, "usr/libexec/idroid-installd"))
	_, dnsErr := os.Stat(filepath.Join(root, "usr/libexec/idroid-dns"))
	_, locErr := os.Stat(filepath.Join(root, "usr/libexec/idroid-location"))
	_, cellErr := os.Stat(filepath.Join(root, "usr/libexec/idroid-cellular"))
	var ino uint64
	if sys, ok := st.Sys().(*syscall.Stat_t); ok {
		ino = sys.Ino
	}
	return fmt.Sprintf("%s daemon=%t inst=%t dns=%t loc=%t cell=%t size=%d mtime=%d ino=%d\n",
		ownJobsStampVersion, daemonErr == nil, instErr == nil, dnsErr == nil, locErr == nil, cellErr == nil, st.Size(), st.ModTime().UnixNano(), ino)
}

func ensureOwnJobs(root string) error {
	if isWatch(root) || isVision(root) {
		return nil
	}
	xpcDir := filepath.Join(root, "System/Library/xpc")
	cachePath := filepath.Join(xpcDir, "launchd.plist")
	st, err := os.Stat(cachePath)
	if os.IsNotExist(err) {
		return nil
	}
	if err != nil {
		return fmt.Errorf("read launchd.plist: %w", err)
	}
	ownStampPath := filepath.Join(xpcDir, ".launchd.own")
	wantStamp := ownJobsStamp(root, st)
	if b, err := os.ReadFile(ownStampPath); err == nil && string(b) == wantStamp && validBinaryPlist(cachePath) {
		return nil
	}
	raw, err := os.ReadFile(cachePath)
	if err != nil {
		return fmt.Errorf("read launchd.plist: %w", err)
	}
	var doc map[string]any
	if _, err := plist.Unmarshal(raw, &doc); err != nil {
		return fmt.Errorf("unmarshal launchd.plist: %w", err)
	}
	lds, ok := doc["LaunchDaemons"].(map[string]any)
	if !ok {
		return fmt.Errorf("launchd.plist has no LaunchDaemons")
	}
	if ownJobs(root, lds) {
		out, err := plist.Marshal(doc, plist.BinaryFormat)
		if err != nil {
			return fmt.Errorf("marshal launchd.plist: %w", err)
		}
		if err := writeLaunchdCache(cachePath, out); err != nil {
			return err
		}
		if st, err = os.Stat(cachePath); err == nil {
			wantStamp = ownJobsStamp(root, st)
		}
	}
	_ = writeFileAtomic(ownStampPath, []byte(wantStamp))
	return nil
}

func ownJobs(root string, lds map[string]any) bool {
	changed := false
	mdns, _ := lds[mdnsJobKey].(map[string]any)
	services, _ := mdns["MachServices"].(map[string]any)
	const service = "com.apple.dnssd.service"

	if _, daemonErr := os.Stat(filepath.Join(root, "usr/libexec/idroid-daemon")); daemonErr == nil {
		takeDnssd := services != nil
		want := daemonJob(takeDnssd)
		if takeDnssd && services[service] != nil {
			delete(services, service)
			changed = true
		}
		if !reflect.DeepEqual(lds[daemonJobKey], want) {
			lds[daemonJobKey] = want
			changed = true
		}
		for _, legacy := range []string{installerJobKey, dnsJobKey, locationJobKey, cellularJobKey} {
			if lds[legacy] != nil {
				delete(lds, legacy)
				changed = true
			}
		}
		return changed
	}
	if lds[daemonJobKey] != nil {
		delete(lds, daemonJobKey)
		if services != nil {
			services[service] = true
		}
		changed = true
	}

	_, instErr := os.Stat(filepath.Join(root, "usr/libexec/idroid-installd"))
	if instErr == nil || !isTV(root) {
		want := installerJob()
		if !reflect.DeepEqual(lds[installerJobKey], want) {
			changed = true
		}
		lds[installerJobKey] = want
	} else if os.IsNotExist(instErr) && lds[installerJobKey] != nil {
		delete(lds, installerJobKey)
		changed = true
	}
	_, err := os.Stat(filepath.Join(root, "usr/libexec/idroid-dns"))
	if err == nil && services != nil {
		job := map[string]any{
			"Label":            "dev.idroid.dns",
			"ProgramArguments": []any{"/usr/libexec/idroid-dns"},
			"UserName":         "mobile",
			"MachServices":     map[string]any{service: true},
			"RunAtLoad":        true,
			"KeepAlive":        true,
		}
		changed = changed || services[service] != nil || !reflect.DeepEqual(lds[dnsJobKey], job)
		delete(services, service)
		lds[dnsJobKey] = job
	} else if os.IsNotExist(err) && lds[dnsJobKey] != nil && services != nil {
		delete(lds, dnsJobKey)
		services[service] = true
		changed = true
	}
	_, err = os.Stat(filepath.Join(root, "usr/libexec/idroid-location"))
	if err == nil {
		job := locationJob()
		changed = changed || !reflect.DeepEqual(lds[locationJobKey], job)
		lds[locationJobKey] = job
	} else if os.IsNotExist(err) && lds[locationJobKey] != nil {
		delete(lds, locationJobKey)
		changed = true
	}
	_, err = os.Stat(filepath.Join(root, "usr/libexec/idroid-cellular"))
	if err == nil {
		job := cellularJob()
		changed = changed || !reflect.DeepEqual(lds[cellularJobKey], job)
		lds[cellularJobKey] = job
	} else if os.IsNotExist(err) && lds[cellularJobKey] != nil {
		delete(lds, cellularJobKey)
		changed = true
	}
	return changed
}

func phoneRoot(root string) bool {
	switch productName(root) {
	case "", "iPhone OS", "iOS":
	default:
		return false
	}
	b, err := os.ReadFile(filepath.Join(root, "System/Library/Caches/idroid", identityFile))
	if err != nil {
		return os.IsNotExist(err)
	}
	for line := range strings.SplitSeq(string(b), "\n") {
		if model, ok := strings.CutPrefix(line, "machine="); ok {
			return strings.HasPrefix(model, "iPhone")
		}
	}
	return false
}

func screenTimeUsageEnabled(root string) bool {
	if name := productName(root); name != "iPhone OS" && name != "iOS" {
		return false
	}
	raw, err := os.ReadFile(filepath.Join(root, "private/var/mobile/Library/Preferences/com.apple.ScreenTimeAgent.plist"))
	if err != nil {
		return os.IsNotExist(err)
	}
	var prefs map[string]any
	_, err = plist.Unmarshal(raw, &prefs)
	return err == nil && prefs["ScreenTimeEnabled"] != false
}

func jobCmd(args []string) (result error) {
	fl := flag.NewFlagSet("job", flag.ExitOnError)
	root := fl.String("root", "", "the root")
	vision := fl.Bool("vision", false, "require the supported visionOS build and shared cache")
	companion := fl.Bool("watch-companion", false, "restore WatchConnectivity on demand on iPhone")
	carPlay := fl.Bool("carplay", false, "restore the iPhone's CarPlay services on demand")
	packages := fl.Bool("packages", false, "register the launch daemons of the rootless bootstrap's packages")
	islandFill := fl.String("island-fill", "", "yes or no: draw the idle Dynamic Island pill in SpringBoard; empty: leave it")
	lockscreen := fl.String("lockscreen", "", "yes or no: keep the phone's lock screen; empty: leave it")
	allCPUs := fl.Bool("all-cpus", false, "ikernel will run on every CPU Android allows: ask each about PACGA")
	fl.Parse(args)
	if *root == "" || fl.NArg() != 0 {
		usage()
	}
	pacgaOnAllCPUs = *allCPUs
	if *islandFill != "" && *islandFill != "yes" && *islandFill != "no" {
		usage()
	}
	if *lockscreen != "" && *lockscreen != "yes" && *lockscreen != "no" {
		usage()
	}
	if *vision || isVision(*root) {
		if err := checkVisionRoot(*root); err != nil {
			return err
		}
		clearSetAside(*root)
		if err := refreshCachePatches(*root); err != nil {
			return err
		}
		if err := prepareVisionServices(*root); err != nil {
			return err
		}
		return refreshSoftPacga(*root, pacgaProbe)
	}
	if isTV(*root) {
		clearSetAside(*root)
		if err := disableSystemDaemons(filepath.Join(*root, "private/var/db/com.apple.xpc.launchd"), false, true, false, nil); err != nil {
			return err
		}
		if err := pruneLaunchdCache(*root); err != nil {
			return err
		}
		if err := ensureOwnJobs(*root); err != nil {
			return err
		}
		if err := ensureTVNoAutoSleep(*root); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot disable TV auto-sleep: %v\n", err)
		}
		if err := disableTVEnhanceDialogue(*root); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot disable TV EnhanceDialogue DSP: %v\n", err)
		}
		if err := quarantineZeroedContainerDBs(*root); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot check container databases: %v\n", err)
		}
		return refreshSoftPacga(*root, pacgaProbe)
	}
	if isMac(*root) {
		clearSetAside(*root)
		if err := ensureMacApplicationsLinks(*root); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot link macOS Applications: %v\n", err)
		}
		if err := refreshMacLaunchd(*root); err != nil {
			return err
		}
		if err := refreshMacCachePatches(*root); err != nil {
			return err
		}
		if err := refreshSoftPacga(*root, pacgaProbe); err != nil {
			return err
		}
		if err := ensureMacGuestJobs(*root); err != nil {
			return err
		}
		if err := ensureMacDisplayOverride(*root); err != nil {
			return err
		}
		if err := ensureMacHomeDirectories(*root); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot prepare macOS home directories: %v\n", err)
		}
		if err := enableMacApps(*root); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot enable macOS Apps: %v\n", err)
		}
		if err := refreshMacDockDefaults(*root); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot refresh macOS Dock defaults: %v\n", err)
		}
		if err := syncMacEthernet(*root); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot set macOS's Ethernet address: %v\n", err)
		}
		if err := refreshMacClickToShowDesktop(*root); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot turn off click to show the desktop: %v\n", err)
		}
		if err := removeMacRestoreLog(*root); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot remove the system updates' log: %v\n", err)
		}
		if err := ensureMacLinearWindowServerSurfaces(*root); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot set the WindowServer surface default: %v\n", err)
		}
		if err := preferMacLoginJPEG(*root); err != nil {
			return err
		}
		if err := refreshMacDarwinShadowHash(*root); err != nil {
			return err
		}
		if err := refreshMacAdminGroup(*root); err != nil {
			return err
		}
		if err := refreshMacDeveloperGroup(*root); err != nil {
			return err
		}
		if err := refreshMacLoginHint(*root); err != nil {
			return err
		}
		if err := refreshMacSetuidModes(*root); err != nil {
			return err
		}
		return refreshMacDefaultWallpaper(*root)
	}
	var packagesErr error
	if !*packages {
		if packagesErr = syncPackageJobs(*root, false); packagesErr != nil {
			packagesErr = fmt.Errorf("the packages' launch daemons are still registered: %w", packagesErr)
		}
	}
	if err := syncTweakDaemons(*root, *packages && !isWatch(*root)); err != nil {
		fmt.Fprintf(os.Stderr, "fwprep: cannot list the daemons tweaks ask for: %v\n", err)
	}
	if err := seedWatchRestore(*root); err != nil {
		fmt.Fprintf(os.Stderr, "fwprep: cannot initialize watch restore status: %v\n", err)
	}
	if !isWatch(*root) && !isTV(*root) {
		var fill *bool
		if *islandFill != "" {
			fill = boolPtr(*islandFill == "yes")
		}
		if err := syncSpringBoardManagedPrefs(*root, *lockscreen != "", *lockscreen == "yes", fill, true); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot set SpringBoard preferences: %v\n", err)
		}
		if err := preparePadSpeakerAudio(*root); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot prepare iPad speaker audio: %v\n", err)
		}
	}
	restored, err := syncPackageServices(*root, *packages && !isWatch(*root))
	if err != nil {
		fmt.Fprintf(os.Stderr, "fwprep: cannot list the packages' IOKit services: %v\n", err)
		if !*packages {
			packagesErr = errors.Join(packagesErr, fmt.Errorf("the packages' IOKit services are still listed: %w", err))
		}
	}
	phone := (*carPlay || *companion) && phoneRoot(*root)
	if phone && *companion {
		restored["com.apple.wcd"] = true
	}
	if phone && *carPlay {
		restored["com.apple.carkitd"] = true
		restored["com.apple.caraccessoryd"] = true
	}
	withoutUsage := restored
	if screenTimeUsageEnabled(*root) {
		restored = maps.Clone(restored)
		restored["com.apple.contextstored"] = true
		restored["com.apple.coreduetd"] = true
		restored["com.apple.UsageTrackingAgent"] = true
	}
	if len(restored) == 0 {
		if err := syncRestoredJobs(*root, nil); err != nil {
			packagesErr = errors.Join(packagesErr, fmt.Errorf("optional firmware jobs are still registered: %w", err))
		}
	}
	if phoneRoot(*root) {
		res, err := repairOwners(*root, []verifiedFileSpec{keychainOwnerSpec})
		if err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot restore the keychain's owner: %v\n", err)
		}
		if res.repaired > 0 {
			fmt.Fprintf(os.Stderr, "fwprep: restored the owner of %d keychain files\n", res.repaired)
		}
	}
	stageErr := stageSystemApps(*root)
	launchdDB := filepath.Join(*root, "private/var/db/com.apple.xpc.launchd")
	jobErr := disableDaemonsBut(launchdDB, isWatch(*root), restored)
	if jobErr == nil {
		jobErr = pruneLaunchdCache(*root)
	}
	if errors.Is(stageErr, errLaunchIndex) {
		indexErr := stageErr
		defer func() { result = errors.Join(indexErr, result) }()
		stageErr = nil
	}
	if stageErr != nil || jobErr != nil || packagesErr != nil {
		return errors.Join(packagesErr, stageErr, jobErr)
	}
	if err := refreshCachePatches(*root); err != nil {
		return errors.Join(err, ensureOwnJobs(*root))
	}
	if err := refreshSoftPacga(*root, pacgaByCore); err != nil {
		return errors.Join(err, ensureOwnJobs(*root))
	}
	if !isWatch(*root) {
		if err := syncWifiService(*root, true); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot refresh Wi-Fi service: %v\n", err)
		}
		if err := seedAirPlayClock(*root); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot set AirPlay's network clock: %v\n", err)
		}
		seedScreenRecording(*root)
		if err := seedManagedGlobalPrefs(*root, false); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot set managed global preferences: %v\n", err)
		}
	}
	if err := ensureOwnJobs(*root); err != nil {
		return err
	}
	if len(restored) > 0 {
		err := syncRestoredJobs(*root, restored)
		if err != nil && phone && len(restored) > len(withoutUsage) {
			fmt.Fprintf(os.Stderr, "fwprep: retrying without Screen Time usage jobs: %v\n", err)
			if err = syncRestoredJobs(*root, withoutUsage); err == nil {
				err = disableDaemonsBut(launchdDB, isWatch(*root), withoutUsage)
			}
		}
		if err != nil {
			if phone {
				restoreErr := fmt.Errorf("restore optional firmware jobs: %w", err)
				defer func() { result = errors.Join(restoreErr, result) }()
			} else {
				fmt.Fprintf(os.Stderr, "fwprep: cannot bring back the jobs of the packages' IOKit services: %v\n", err)
			}
		}
	}
	if err := syncPackageJobs(*root, *packages && !isWatch(*root)); err != nil {
		if !*packages {
			return fmt.Errorf("the packages' launch daemons are still registered: %w", err)
		}
		fmt.Fprintf(os.Stderr, "fwprep: cannot register the packages' launch daemons: %v\n", err)
	}
	if err := saveCPUOverlay(filepath.Join(*root, "private/preboot/Cryptexes/OS", iosCacheDir)); err != nil {
		return err
	}
	clearSetAside(*root)
	if err := quarantineZeroedContainerDBs(*root); err != nil {
		fmt.Fprintf(os.Stderr, "fwprep: cannot check container databases: %v\n", err)
	}
	return quarantineBrokenPosters(*root)
}
