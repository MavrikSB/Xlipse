

package main

import (
	"flag"
	"fmt"
	"os"
	"path/filepath"
	"reflect"
	"strings"

	"github.com/blacktop/go-plist"
)



const launchdPruneVersion = "p1-2-v24\n"











var launchdDisabledLabels = []string{
	"com.apple.fairplayd.H2",
	"com.apple.fairplayd.A2",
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
	"com.apple.dockaccessoryd",
	"com.apple.nfcd",

	"com.apple.OTACrashCopier",
	"com.apple.mobile.softwareupdated",
	"com.apple.DumpBasebandCrash",
	"com.apple.terminusd",

	"com.apple.osanalytics.osanalyticshelper",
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
	"com.apple.spotlightknowledged",
	"com.apple.spotlightknowledged.updater",
	"com.apple.parsecd",
	"com.apple.triald",
	"com.apple.fitcore",
	"com.apple.fitcore.session",
	"com.apple.activityawardsd",
	"com.apple.activitysharingd",


	"com.apple.ThreadCommissionerService",

	"com.apple.sirittsd",
	"com.apple.ospredictiond",
	"com.apple.milod",

	"com.apple.CommCenter",
	"com.apple.CommCenterMobileHelper",
	"com.apple.telephonyutilities.callservicesd",
	"com.apple.callverificationd",
	"com.apple.voicemail.vmd",
	"com.apple.imagent",
	"com.apple.transparencyd",
	"com.apple.StatusKitAgent",
	"com.apple.sociallayerd",
	"com.apple.cmfsyncagent",


	"com.apple.backupd",
	"com.apple.ind",
	"com.apple.ndoagent",
	"com.apple.devicecheckd",
	"com.apple.amsengagementd",
	"com.apple.watchlistd",
	"com.apple.videosubscriptionsd",
	"com.apple.gamed",
	"com.apple.gamepolicyd",
	"com.apple.passd",
	"com.apple.seserviced",
	"com.apple.frauddefensed",

	"com.apple.routined",
	"com.apple.Maps.mapspushd",
	"com.apple.healthd",


	"com.apple.ScreenTimeSettingsAgent",
	"com.apple.UsageTrackingAgent",
	"com.apple.FamilyControlsAgent",
	"com.apple.ManagedSettingsAgent",
	"com.apple.familycircled",
	"com.apple.askpermissiond",
	"com.apple.deviceconfigurationd",
	"com.apple.DeviceConfigurationAgent",
	"com.apple.appmanagedfeaturesd",

	"com.apple.cloudpaird",
	"com.apple.coreservices.useractivityd",
	"com.apple.deviceaccessd",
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
	"com.apple.pfd",
	"com.apple.mediaanalysisd",

	"com.apple.searchd",
	"com.apple.AccessibilityUIServer",
	"com.apple.accessibility.axassetsd",
	"com.apple.corespotlightservice",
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
	"com.apple.syncdefaultsd",
	"com.apple.findmy.findmylocated",
	"com.apple.icloud.findmydeviced",
	"com.apple.icloud.searchpartyd",
}














































































var launchdReenabledLabels = append([]string{
	"com.apple.biomed",
	"com.apple.spotlight.IndexAgent",
	"com.apple.homed",
	"com.apple.rapportd",
	"com.apple.accessoryd",
	"com.apple.caraccessoryd",
	"com.apple.carkitd",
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
}, accountServiceLabels...)

var launchdDisabledAppExtensions = []string{
	"/System/Library/ExtensionKit/Extensions/AmbientPhotoFramePosterProvider.appex",
	"/System/Library/ExtensionKit/Extensions/AvatarPosterExtension.appex",
	"/System/Library/ExtensionKit/Extensions/ClockPosterExtension.appex",
	"/System/Library/ExtensionKit/Extensions/CollectionsPoster.appex",
	"/System/Library/ExtensionKit/Extensions/DynamicBackgroundPosterExtension.appex",
	"/System/Library/ExtensionKit/Extensions/GradientBackgroundPosterExtension.appex",
	"/System/Library/ExtensionKit/Extensions/PhotosPosterProvider.appex",
	"/System/Library/Frameworks/ContactsUI.framework/PlugIns/MonogramPosterExtension.appex",
	"/System/Library/PrivateFrameworks/AmbientUI.framework/PlugIns/InfographPoster.appex",
	"/System/Library/PrivateFrameworks/ClockPoster.framework/PlugIns/ClockPosterExtension.appex",
}

var launchdEagerLabels = map[string]bool{
	"com.apple.chronod": true,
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

func validBinaryPlist(path string) bool {
	raw, err := os.ReadFile(path)
	if err != nil || len(raw) < 8 || string(raw[:8]) != "bplist00" {
		return false
	}
	var doc map[string]any
	_, err = plist.Unmarshal(raw, &doc)
	return err == nil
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
	if origErr == nil {
		var err error
		raw, err = os.ReadFile(origPath)
		if err != nil {
			return fmt.Errorf("read launchd.plist.orig: %w", err)
		}
		if _, err := plist.Unmarshal(raw, &doc); err != nil {




			if cacheErr != nil {
				return fmt.Errorf("unmarshal launchd.plist.orig: %w", err)
			}
			doc = nil
			if raw, err = os.ReadFile(cachePath); err != nil {
				return fmt.Errorf("read launchd.plist: %w", err)
			}
			if _, err := plist.Unmarshal(raw, &doc); err != nil {
				return fmt.Errorf("unmarshal launchd.plist: %w", err)
			}
			if err := writeFileAtomic(origPath, raw); err != nil {
				return fmt.Errorf("backup launchd.plist: %w", err)
			}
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
		if err := writeFileAtomic(origPath, raw); err != nil {
			return fmt.Errorf("backup launchd.plist: %w", err)
		}
	} else {
		return origErr
	}

	watch := isWatch(root)
	keep := chosenPosterKeeps(root, doc)
	if b, err := os.ReadFile(stampPath); err == nil && string(b) == launchdPruneVersion &&
		posterCacheConsistent(cachePath, keep) {
		return nil
	}
	pruneLaunchdDocFor(doc, watch, keep)
	if lds, ok := doc["LaunchDaemons"].(map[string]any); ok && !watch {
		ownJobs(root, lds)
	}

	out, err := plist.Marshal(doc, plist.BinaryFormat)
	if err != nil {
		return fmt.Errorf("marshal launchd.plist: %w", err)
	}
	if err := writeFileAtomic(cachePath, out); err != nil {
		return fmt.Errorf("write launchd.plist: %w", err)
	}
	return writeFileAtomic(stampPath, []byte(launchdPruneVersion))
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
	"com.apple.biomed",
	"com.apple.spotlight.IndexAgent",
	"com.apple.homed",
	"com.apple.rapportd",
	"com.apple.accessoryd",
	"com.apple.caraccessoryd",
	"com.apple.carkitd",
	"com.apple.healthlited",
	"com.apple.locationd",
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

func pruneLaunchdDoc(doc map[string]any) { pruneLaunchdDocFor(doc, false, nil) }

func chosenPosterKeeps(root string, doc map[string]any) map[string]bool {
	keepAll := map[string]bool{}
	for _, key := range launchdDisabledAppExtensions {
		keepAll[key] = true
	}
	appex, ok := doc["AppExtensions"].(map[string]any)
	if !ok {
		return keepAll
	}
	var prefs []string
	anyFile, anyParsed := false, false
	for _, name := range []string{"com.apple.PosterBoard.plist", "com.apple.PosterBoard.unprotectedUserDefaults.plist"} {
		raw, err := os.ReadFile(filepath.Join(root, "private/var/mobile/Library/Preferences", name))
		if err != nil {
			continue
		}
		anyFile = true
		var v any
		if _, err := plist.Unmarshal(raw, &v); err == nil {
			anyParsed = true
			collectStrings(v, &prefs)
		}
	}
	if !anyFile {
		return nil
	}
	if !anyParsed || len(prefs) == 0 {
		return keepAll
	}
	keep := map[string]bool{}
	for _, key := range launchdDisabledAppExtensions {
		entry, _ := appex[key].(map[string]any)
		info, _ := entry["_infoPlist"].(map[string]any)
		bundleID, _ := info["CFBundleIdentifier"].(string)
		exe, _ := entry["_executablePath"].(string)
		for _, s := range prefs {
			if (bundleID != "" && strings.Contains(s, bundleID)) || (exe != "" && strings.Contains(s, exe)) {
				keep[key] = true
				break
			}
		}
	}
	if len(keep) == 0 {
		return keepAll
	}
	return keep
}

func posterCacheConsistent(cachePath string, keep map[string]bool) bool {
	raw, err := os.ReadFile(cachePath)
	if err != nil {
		return false
	}
	var doc map[string]any
	if _, err := plist.Unmarshal(raw, &doc); err != nil {
		return false
	}
	appex, ok := doc["AppExtensions"].(map[string]any)
	if !ok {
		return false
	}
	for _, key := range launchdDisabledAppExtensions {
		_, present := appex[key]
		if present != keep[key] {
			return false
		}
	}
	return true
}

func collectStrings(v any, out *[]string) {
	switch t := v.(type) {
	case string:
		*out = append(*out, t)
	case []any:
		for _, e := range t {
			collectStrings(e, out)
		}
	case map[string]any:
		for _, e := range t {
			collectStrings(e, out)
		}
	}
}

func pruneLaunchdDocFor(doc map[string]any, watch bool, keepAppex map[string]bool) {
	if lds, ok := doc["LaunchDaemons"].(map[string]any); ok {
		disabled := map[string]bool{}
		for _, l := range disabledLabels(watch) {
			disabled[l] = true
		}
		for key, rawJob := range lds {
			job, ok := rawJob.(map[string]any)
			if !ok {
				continue
			}
			label, _ := job["Label"].(string)
			if launchdCoreKeepLabels[label] || launchdEagerLabels[label] || (watch && watchKeepLabels[label]) {
				continue
			}
			if disabled[label] {
				delete(lds, key)
				continue
			}
			delete(job, "RunAtLoad")
			delete(job, "KeepAlive")


			if watch || label != "com.apple.weatherd" {
				delete(job, "LaunchEvents")
			}
		}
	}
	if appex, ok := doc["AppExtensions"].(map[string]any); ok {
		for _, key := range launchdDisabledAppExtensions {
			if !keepAppex[key] {
				delete(appex, key)
			}
		}
	}
}

const installerJobKey = "/System/Library/LaunchDaemons/dev.idroid.installd.plist"
const dnsJobKey = "/System/Library/LaunchDaemons/dev.idroid.dns.plist"
const locationJobKey = "/System/Library/LaunchDaemons/dev.idroid.location.plist"
const mdnsJobKey = "/System/Library/LaunchDaemons/com.apple.mDNSResponder.plist"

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

func ensureOwnJobs(root string) error {
	if isWatch(root) {
		return nil
	}
	cachePath := filepath.Join(root, "System/Library/xpc/launchd.plist")
	raw, err := os.ReadFile(cachePath)
	if os.IsNotExist(err) {
		return nil
	}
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
	if !ownJobs(root, lds) {
		return nil
	}
	out, err := plist.Marshal(doc, plist.BinaryFormat)
	if err != nil {
		return fmt.Errorf("marshal launchd.plist: %w", err)
	}
	if err := writeFileAtomic(cachePath, out); err != nil {
		return fmt.Errorf("write launchd.plist: %w", err)
	}
	return nil
}

func ownJobs(root string, lds map[string]any) bool {
	want := installerJob()
	changed := !reflect.DeepEqual(lds[installerJobKey], want)
	lds[installerJobKey] = want
	mdns, _ := lds[mdnsJobKey].(map[string]any)
	services, _ := mdns["MachServices"].(map[string]any)
	const service = "com.apple.dnssd.service"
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
	return changed
}

func jobCmd(args []string) error {
	fl := flag.NewFlagSet("job", flag.ExitOnError)
	root := fl.String("root", "", "the root")
	fl.Parse(args)
	if *root == "" || fl.NArg() != 0 {
		usage()
	}
	if isMac(*root) {
		if err := refreshMacLaunchd(*root); err != nil {
			return err
		}
		if err := refreshMacCachePatches(*root); err != nil {
			return err
		}
		if err := ensureMacDNSJob(*root); err != nil {
			return err
		}
		if err := ensureMacDisplayOverride(*root); err != nil {
			return err
		}

		if err := syncMacEthernet(*root); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot set macOS's Ethernet address: %v\n", err)
		}
		if err := preferMacLoginJPEG(*root); err != nil {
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
	if err := stageSystemApps(*root); err != nil {
		return err
	}
	if err := disableDaemons(filepath.Join(*root, "private/var/db/com.apple.xpc.launchd"), isWatch(*root)); err != nil {
		return err
	}
	if err := pruneLaunchdCache(*root); err != nil {
		return err
	}
	if err := refreshCachePatches(*root); err != nil {
		return err
	}
	if err := refreshSoftPacga(*root, pacgaByCore); err != nil {
		return err
	}
	if !isWatch(*root) {
		if err := syncWifiService(*root, true); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot refresh Wi-Fi service: %v\n", err)
		}
		if err := seedAirPlayClock(*root); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot set AirPlay's network clock: %v\n", err)
		}
	}
	if err := ensureOwnJobs(*root); err != nil {
		return err
	}
	if err := saveCPUOverlay(filepath.Join(*root, "private/preboot/Cryptexes/OS", iosCacheDir)); err != nil {
		return err
	}
	clearSetAside(*root)

	return quarantineBrokenPosters(*root)
}
