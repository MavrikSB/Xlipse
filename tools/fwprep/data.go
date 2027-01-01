// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"crypto/rand"
	"errors"
	"flag"
	"fmt"
	"io"
	"io/fs"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"time"

	"github.com/blacktop/go-plist"
	"golang.org/x/sys/unix"
)

func prepareData(root, ikernel string, lockscreen bool, islandFill string) error {
	vision := isVision(root)
	if vision {
		if err := checkVisionRoot(root); err != nil {
			return err
		}
	}
	v := filepath.Join(root, "private/var")
	devID, err := ensureDeviceIdentity(root)
	if err != nil {
		return fmt.Errorf("device identity: %w", err)
	}
	if err := os.MkdirAll(filepath.Join(root, "private/xarts"), 0o755); err != nil {
		return err
	}
	if err := touch(filepath.Join(root, "private/xarts", devID.UUID+".gl")); err != nil {
		return err
	}
	for _, d := range []string{"tmp", "vm", "boot", "containers/Shared/SystemGroup", "containers/Data/System",
		"containers/Bundle/Application", "mobile/Library/Preferences", "mobile/Library/Caches", "mobile/Media",
		"root/Library/Preferences", "root/Library/Caches", "db/timezone", "run/lockdown", "logs/CrashReporter",
		"installd/Library/Caches", "keybags"} {
		if err := os.MkdirAll(filepath.Join(v, d), 0o755); err != nil {
			return err
		}
	}
	if err := os.Chmod(filepath.Join(v, "tmp"), 0o777|os.ModeSticky); err != nil {
		return err
	}
	if err := os.Chmod(filepath.Join(v, "keybags"), 0o700); err != nil {
		return err
	}
	localtime := filepath.Join(v, "db/timezone/localtime")
	os.Remove(localtime)
	if err := os.Symlink("/usr/share/zoneinfo/UTC", localtime); err != nil {
		return err
	}

	if err := makeDisk(root, ikernel); err != nil {
		return err
	}

	persona := filepath.Join(v, "keybags/persona.kb")
	if _, err := os.Lstat(persona); os.IsNotExist(err) {
		if err := writePlist(persona, map[string]any{
			"UsePersonaManifestVersion": 1, "UsePersonaGenerationID": 1, "UserPersonaDictionary": map[string]any{}}); err != nil {
			return err
		}
	}
	if err := writePlist(filepath.Join(v, "mobile/Library/Preferences/com.apple.purplebuddy.plist"), map[string]any{
		"SetupDone": true, "SetupFinishedAllSteps": true, "SetupState": "SetupUsingAssistant", "SetupVersion": 11,
		"ForceNoBuddy": true, "SetupLastExit": time.Date(2026, 12, 1, 0, 0, 0, 0, time.UTC), "setupMigratorVersion": 13,
		"HSA2UpgradeMiniBuddy3Ran": true, "PaymentMiniBuddy4Ran": true, "Language": "en-US", "Locale": "en_US"}); err != nil {
		return err
	}
	if isWatch(root) {
		if err := writePlist(filepath.Join(v, "mobile/Library/Preferences/com.apple.nanobuddy.plist"), map[string]any{
			"ForceNoBuddy": true, "SetupDone": true}); err != nil {
			return err
		}
		if err := seedWatchRestore(root); err != nil {
			return err
		}
	}
	if isTV(root) {
		if _, err := os.Stat(filepath.Join(root, "System/Library/CoreServices/BreadBoard.app")); os.IsNotExist(err) {
			if err := writePlistIfMissing(filepath.Join(v, "mobile/Library/Preferences/com.apple.PineBoardServices.plist"),
				map[string]any{"WatchListButtonEnabled": false}); err != nil {
				return err
			}
			if err := ensureTVNoAutoSleep(root); err != nil {
				return err
			}
		}
		if err := disableTVEnhanceDialogue(root); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot disable TV EnhanceDialogue DSP: %v\n", err)
		}
	} else if vision {
		if err := seedVisionHome(v); err != nil {
			return fmt.Errorf("visionOS Home: %w", err)
		}
	} else if !isWatch(root) {
		seedScreenRecording(root)
		if err := preparePadSpeakerAudio(root); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot prepare iPad speaker audio: %v\n", err)
		}
	}
	managed := filepath.Join(v, "Managed Preferences/mobile")
	if err := os.MkdirAll(managed, 0o755); err != nil {
		return err
	}
	if !vision {
		disableHomeDoublePress := !isWatch(root) && !isTV(root)
		if islandFill == "keep" {
			if _, err := os.Lstat(filepath.Join(root, springBoardManagedRelPath)); !os.IsNotExist(err) {
				if err != nil {
					fmt.Fprintf(os.Stderr, "fwprep: cannot stat SpringBoard managed preferences: %v\n", err)
				}
			} else if err := syncSpringBoardManagedPrefs(root, true, lockscreen, boolPtr(false), disableHomeDoublePress); err != nil {
				fmt.Fprintf(os.Stderr, "fwprep: cannot update SpringBoard managed preferences: %v\n", err)
			}
		} else if err := syncSpringBoardManagedPrefs(root, true, lockscreen, boolPtr(islandFill == "yes" && !isWatch(root)), disableHomeDoublePress); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: cannot update SpringBoard managed preferences: %v\n", err)
		}
	}
	if err := seedManagedGlobalPrefs(root, isWatch(root)); err != nil {
		if !errors.Is(err, errMalformedManagedGlobalPrefs) {
			return err
		}
		fmt.Fprintf(os.Stderr, "fwprep: keeping damaged managed global preferences: %v\n", err)
	}
	if err := seedManagedCoreAnimationPrefs(root); err != nil {
		if !errors.Is(err, errMalformedManagedCoreAnimationPrefs) {
			return err
		}
		fmt.Fprintf(os.Stderr, "fwprep: keeping damaged managed Core Animation preferences: %v\n", err)
	}
	if err := stageSystemApps(root); err != nil {
		if !errors.Is(err, errLaunchIndex) {
			return err
		}
		fmt.Fprintln(os.Stderr, "fwprep: LaunchServices index unavailable, deferring legacy app migration")
	}
	if err := markMigrated(root, v); err != nil {
		return err
	}
	if vision {
		return prepareVisionServices(root)
	}
	if err := pruneLaunchdCache(root); err != nil {
		return err
	}
	if err := ensureOwnJobs(root); err != nil {
		return err
	}
	return disableSystemDaemons(filepath.Join(v, "db/com.apple.xpc.launchd"), isWatch(root), isTV(root), false, nil)
}

const (
	deepFramebufferKey = "CAEnableDeepFramebuffer"
	arkitPlaneMLKey    = "com.apple.arkit.planeEstimation.mlOnANEDevices"
)

var (
	errMalformedManagedGlobalPrefs        = errors.New("malformed managed global preferences")
	errMalformedManagedCoreAnimationPrefs = errors.New("malformed managed Core Animation preferences")
)

func seedManagedCoreAnimationPrefs(root string) error {
	path := filepath.Join(root, "private/var/Managed Preferences/mobile/com.apple.coreanimation.plist")
	if raw, err := os.ReadFile(path); err == nil {
		var doc any
		if _, err := plist.Unmarshal(raw, &doc); err != nil {
			return fmt.Errorf("%w: %s: %v", errMalformedManagedCoreAnimationPrefs, path, err)
		}
		if _, ok := doc.(map[string]any); !ok {
			return fmt.Errorf("%w: %s: not a dictionary", errMalformedManagedCoreAnimationPrefs, path)
		}
	} else if !os.IsNotExist(err) {
		return err
	}
	return mergePlist(path, map[string]any{"CAEnableMedina": false})
}

func seedManagedGlobalPrefs(root string, watch bool) error {
	path := filepath.Join(root, "private/var/Managed Preferences/mobile/.GlobalPreferences.plist")
	want := map[string]any{deepFramebufferKey: false}
	if !watch {
		want[arkitPlaneMLKey] = false
	}
	missing := map[string]any{}
	if raw, err := os.ReadFile(path); err == nil {
		var doc any
		if _, err := plist.Unmarshal(raw, &doc); err != nil {
			return fmt.Errorf("%w: %s: %v", errMalformedManagedGlobalPrefs, path, err)
		}
		prefs, ok := doc.(map[string]any)
		if !ok {
			return fmt.Errorf("%w: %s: not a dictionary", errMalformedManagedGlobalPrefs, path)
		}
		for k, v := range want {
			if _, ok := prefs[k]; !ok {
				missing[k] = v
			}
		}
		if len(missing) == 0 {
			return nil
		}
	} else if !os.IsNotExist(err) {
		return err
	} else {
		missing = want
	}
	return mergePlist(path, missing)
}

var prunedPosterApps = map[string]bool{
	"AegirProxyApp.app":         true,
	"EmojiPoster.app":           true,
	"GradientPoster.app":        true,
	"KaleidoscopePosterApp.app": true,
	"PridePosterApp.app":        true,
	"UnityPosterApp.app":        true,
	"WeatherPosterApp.app":      true,
}

func moveReplace(src, dst string) error {
	if err := os.MkdirAll(filepath.Dir(dst), 0o755); err != nil {
		return err
	}
	if _, err := os.Lstat(dst); err == nil {
		if err := os.RemoveAll(dst); err != nil {
			return err
		}
	}
	return os.Rename(src, dst)
}

const mcmMetadataFile = ".com.apple.mobile_container_manager.metadata.plist"

func randomUUID() (string, error) {
	var b [16]byte
	if _, err := rand.Read(b[:]); err != nil {
		return "", err
	}
	b[6] = (b[6] & 0x0f) | 0x40
	b[8] = (b[8] & 0x3f) | 0x80
	return fmt.Sprintf("%08X-%04X-%04X-%04X-%012X", b[0:4], b[4:6], b[6:8], b[8:10], b[10:16]), nil
}

func appBundleID(appDir string) (string, error) {
	b, err := os.ReadFile(filepath.Join(appDir, "Info.plist"))
	if err != nil {
		return "", err
	}
	var info map[string]any
	if _, err := plist.Unmarshal(b, &info); err != nil {
		return "", err
	}
	id, _ := info["CFBundleIdentifier"].(string)
	if id == "" {
		return "", fmt.Errorf("missing CFBundleIdentifier")
	}
	return id, nil
}

func existingBundleContainers(bundlesDir string) map[string]string {
	existing := map[string]string{}
	entries, err := os.ReadDir(bundlesDir)
	if err != nil {
		return existing
	}
	for _, e := range entries {
		if !e.IsDir() {
			continue
		}
		dir := filepath.Join(bundlesDir, e.Name())
		b, err := os.ReadFile(filepath.Join(dir, mcmMetadataFile))
		if err != nil {
			continue
		}
		var meta map[string]any
		if _, err := plist.Unmarshal(b, &meta); err == nil {
			if id, _ := meta["MCMMetadataIdentifier"].(string); id != "" {
				existing[id] = dir
			}
		}
	}
	return existing
}

func hasMatchingAppBundle(dir, bundleID string) (bool, error) {
	entries, err := os.ReadDir(dir)
	if err != nil {
		return false, err
	}
	var invalid error
	for _, e := range entries {
		if !e.IsDir() || !strings.HasSuffix(e.Name(), ".app") {
			continue
		}
		app := filepath.Join(dir, e.Name())
		id, err := appBundleID(app)
		if err != nil {
			invalid = fmt.Errorf("read installed bundle %s: %w", app, err)
		} else if id != bundleID {
			invalid = fmt.Errorf("installed bundle %s has identifier %q, want %q", app, id, bundleID)
		} else {
			return true, nil
		}
	}
	return false, invalid
}

func stageIntoBundleContainer(src, bundlesDir, bundleID string, existing map[string]string) error {
	name := filepath.Base(src)
	if dir, ok := existing[bundleID]; ok {
		if err := moveReplace(src, filepath.Join(dir, name)); err != nil {
			return err
		}
		_ = os.Remove(filepath.Join(dir, "SerializedPlaceholder.ipa"))
		return nil
	}
	uuid, err := randomUUID()
	if err != nil {
		return err
	}
	dir := filepath.Join(bundlesDir, uuid)
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return err
	}
	meta := map[string]any{
		"MCMMetadataActiveDPClass": -1,
		"MCMMetadataContentClass":  1,
		"MCMMetadataCreator":       "com.apple.mobile.installd",
		"MCMMetadataIdentifier":    bundleID,
		"MCMMetadataInfo": map[string]any{
			"com.apple.MobileInstallation.ContentProtectionClass": -1,
		},
		"MCMMetadataOwnership": map[string]any{
			"gid":     33,
			"mode":    "u+rwx,g+rx,o+rx",
			"uid":     33,
			"version": 1,
		},
		"MCMMetadataSchemaVersion": 1,
		"MCMMetadataUUID":          uuid,
		"MCMMetadataVersion":       11,
	}
	raw, err := plist.Marshal(meta, plist.BinaryFormat)
	if err != nil {
		_ = os.RemoveAll(dir)
		return err
	}
	if err := writeFileAtomic(filepath.Join(dir, mcmMetadataFile), raw); err != nil {
		_ = os.RemoveAll(dir)
		return err
	}
	if err := os.Rename(src, filepath.Join(dir, name)); err != nil {
		_ = os.RemoveAll(dir)
		return err
	}
	existing[bundleID] = dir
	return nil
}

var errLaunchIndex = errors.New("invalidate LaunchServices caches")

func clearLaunchServicesCaches(root string) error {
	guest, err := os.OpenRoot(root)
	if err != nil {
		return err
	}
	defer guest.Close()
	tree := guest.FS()
	for _, parent := range []string{
		"private/var/mobile/Containers/Data/InternalDaemon",
		"private/var/containers/Data/InternalDaemon",
		"private/var/containers/Data/System",
	} {
		dirs, err := fs.ReadDir(tree, parent)
		if err != nil && !os.IsNotExist(err) {
			return err
		}
		for _, dir := range dirs {
			if !dir.IsDir() {
				continue
			}
			cache := parent + "/" + dir.Name() + "/Library/Caches"
			files, err := fs.ReadDir(tree, cache)
			if err != nil && !os.IsNotExist(err) {
				return err
			}
			for _, file := range files {
				name := strings.TrimPrefix(file.Name(), "SystemDataOnly-")
				if !file.Type().IsRegular() || !strings.HasPrefix(name, "com.apple.LaunchServices-") ||
					!strings.HasSuffix(name, ".csstore") {
					continue
				}
				if err := guest.Remove(cache + "/" + file.Name()); err != nil && !os.IsNotExist(err) {
					return err
				}
			}
		}
	}
	return nil
}

func stageSystemApps(root string) error {
	staged := filepath.Join(root, "private/var/staged_system_apps")
	pruned := filepath.Join(staged, ".pruned")
	apps := filepath.Join(root, "Applications")
	bundles := filepath.Join(root, "private/var/containers/Bundle/Application")
	placeholders := filepath.Join(root, "System/Library/AppPlaceholders")

	var existing map[string]string
	var indexErr error
	indexChecked := false
	stage := func(src string, replace bool) error {
		bundleID, err := appBundleID(src)
		if err != nil {
			return fmt.Errorf("read %s Info.plist: %w", filepath.Base(src), err)
		}
		if existing == nil {
			existing = existingBundleContainers(bundles)
		}
		var installed bool
		if dir, ok := existing[bundleID]; !replace && ok {
			installed, err = hasMatchingAppBundle(dir, bundleID)
			if err != nil {
				fmt.Fprintf(os.Stderr, "fwprep: keeping %s: %v\n", src, err)
				return nil
			}
		}
		if !replace && !indexChecked {
			if err := clearLaunchServicesCaches(root); err != nil {
				indexErr = fmt.Errorf("%w: %w", errLaunchIndex, err)
			}
			indexChecked = true
		}
		if indexErr != nil {
			return nil
		}
		if installed {
			return os.RemoveAll(src)
		}
		return stageIntoBundleContainer(src, bundles, bundleID, existing)
	}

	if entries, err := os.ReadDir(staged); err == nil {
		for _, e := range entries {
			if !strings.HasSuffix(e.Name(), ".app") {
				continue
			}
			src := filepath.Join(staged, e.Name())
			if prunedPosterApps[e.Name()] {
				if err := moveReplace(src, filepath.Join(pruned, e.Name())); err != nil {
					return err
				}
				continue
			}
			if err := stage(src, true); err != nil {
				return err
			}
		}
	} else if !os.IsNotExist(err) {
		return err
	}

	for name := range prunedPosterApps {
		src := filepath.Join(apps, name)
		if _, err := os.Lstat(src); err == nil {
			if err := moveReplace(src, filepath.Join(pruned, name)); err != nil {
				return err
			}
		}
	}

	if entries, err := os.ReadDir(placeholders); err == nil {
		for _, e := range entries {
			name := e.Name()
			if !strings.HasSuffix(name, ".app") || prunedPosterApps[name] {
				continue
			}
			src := filepath.Join(apps, name)
			if fi, err := os.Lstat(src); err != nil || !fi.IsDir() {
				continue
			}
			if err := stage(src, false); err != nil {
				return err
			}
		}
	} else if !os.IsNotExist(err) {
		return err
	}
	return indexErr
}

func markMigrated(root, v string) error {
	path := filepath.Join(v, "mobile/Library/Preferences/com.apple.migration.plist")
	if _, err := os.Lstat(path); err == nil {
		return nil
	}
	sysVer := filepath.Join(root, "System/Library/CoreServices/SystemVersion.plist")
	b, err := os.ReadFile(sysVer)
	if err != nil {
		return fmt.Errorf("read SystemVersion.plist: %w", err)
	}
	var sv struct {
		ProductBuildVersion string `plist:"ProductBuildVersion"`
	}
	if _, err := plist.Unmarshal(b, &sv); err != nil {
		return fmt.Errorf("parse SystemVersion.plist: %w", err)
	}
	if sv.ProductBuildVersion == "" {
		return fmt.Errorf("SystemVersion.plist: missing ProductBuildVersion")
	}
	build := sv.ProductBuildVersion
	return writePlist(path, map[string]any{
		"DMLastMigrationResults": map[string]any{
			"buildVersion": build,
			"success":      true,
		},
		"DMUserDataDisposition": map[string]any{
			"EraseIsRapidReturnToService": false,
			"SyntheticDidUpgrade":         false,
			"buildVersion":                build,
		},
		"LastSystemVersion": build,
	})
}

func makeDisk(root, ikernel string) error {
	disks := filepath.Join(filepath.Dir(root), "disks")
	image := filepath.Join(disks, "disk0s1")
	if info, err := os.Lstat(image); err == nil {
		if !info.Mode().IsRegular() {
			return fmt.Errorf("%s is not a regular disk image", image)
		}
		if checkDiskHeader(image) == nil {
			return nil
		}
		if err := os.Remove(image); err != nil {
			return err
		}
	} else if !os.IsNotExist(err) {
		return err
	}
	if err := os.MkdirAll(disks, 0o755); err != nil {
		return err
	}
	f, err := os.Create(image)
	if err != nil {
		return err
	}
	err = f.Truncate(128 << 30)
	f.Close()
	if err != nil {
		os.Remove(image)
		return err
	}
	scratch := filepath.Join(filepath.Dir(root), "fwprep-scratch")
	os.RemoveAll(scratch)
	if err := os.MkdirAll(scratch, 0o755); err != nil {
		return err
	}
	cmd := exec.Command(ikernel, "--root", root, "--scratch", scratch, "--panel-port", "0",
		"/sbin/newfs_apfs", "-C", "-v", "System", "/dev/disk0s1")
	cmd.Dir = filepath.Dir(root)
	out, err := cmd.CombinedOutput()
	os.RemoveAll(scratch)
	if checkDiskHeader(image) != nil {
		os.Remove(image)
		return fmt.Errorf("newfs_apfs did not format disk0s1 (%v): %s", err, lastLines(out, 10))
	}
	return nil
}

func checkDiskHeader(image string) error {
	f, err := os.Open(image)
	if err != nil {
		return err
	}
	defer f.Close()
	var magic [4]byte
	if _, err := f.ReadAt(magic[:], 32); err != nil {
		return fmt.Errorf("reading APFS container magic: %w", err)
	}
	if string(magic[:]) != "NXSB" {
		return errors.New("missing APFS container magic (NXSB)")
	}
	return nil
}

func disableDaemons(dir string, watch bool) error { return disableDaemonsBut(dir, watch, nil) }

func disableDaemonsBut(dir string, watch bool, restored map[string]bool) error {
	return disableSystemDaemons(dir, watch, false, false, restored)
}

func disableSystemDaemons(dir string, watch, tv, vision bool, restored map[string]bool) error {
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return err
	}
	path := filepath.Join(dir, "disabled.plist")
	disabled := map[string]any{}
	var old []byte
	if b, err := os.ReadFile(path); err == nil {
		old = b
		if _, err := plist.Unmarshal(b, &disabled); err != nil || disabled == nil {
			disabled = map[string]any{}
		}
	} else if !os.IsNotExist(err) {
		return err
	}
	for _, label := range launchdReenabledLabels {
		delete(disabled, label)
	}
	if vision {
		delete(disabled, "com.apple.polarisd")
	}
	if watch {
		delete(disabled, "com.apple.healthlited")
	}
	for _, label := range systemDisabledLabels(watch, tv, vision) {
		if restored[label] {
			delete(disabled, label)
			continue
		}
		disabled[label] = true
	}
	b, err := plist.MarshalIndent(disabled, plist.XMLFormat, "\t")
	if err != nil {
		return err
	}
	migrated := filepath.Join(dir, "disabled.migrated")
	if old != nil && bytes.Equal(old, b) {
		if _, err := os.Stat(migrated); err == nil {
			return nil
		}
	}
	if err := writeFileAtomic(path, b); err != nil {
		return err
	}
	return touch(migrated)
}

func touch(path string) error {
	f, err := os.OpenFile(path, os.O_CREATE|os.O_WRONLY, 0o644)
	if err != nil {
		return err
	}
	f.Close()
	now := time.Now()
	return os.Chtimes(path, now, now)
}

func clearSetAside(root string) {
	var errs []error
	for _, d := range []string{"private/var/dirs_cleaner", "private/var/mobile/dirs_cleaner"} {
		dir := filepath.Join(root, d)
		if st, err := os.Lstat(dir); err != nil || !st.IsDir() {
			continue
		}
		old, err := os.ReadDir(dir)
		if err != nil {
			errs = append(errs, err)
		}
		for _, e := range old {
			if err := os.RemoveAll(filepath.Join(dir, e.Name())); err != nil {
				errs = append(errs, err)
			}
		}
	}
	if err := errors.Join(errs...); err != nil {
		fmt.Fprintln(os.Stderr, "fwprep: dirs_cleaner not emptied:", err)
	}
}

const (
	springBoardManagedRelPath = "private/var/Managed Preferences/mobile/com.apple.springboard.plist"
	islandFillKey             = "SBAlwaysRenderSystemApertureFillOnGPU"
	disableHomeDoublePressKey = "SBDisableHomeButtonDoublePress"
)

var guestMetaXattrs = [...]string{"user.idroid.mode", "user.idroid.owner"}

func readGuestMetaXattrs(fd int) map[string][]byte {
	var saved map[string][]byte
	var buf [64]byte
	for _, name := range guestMetaXattrs {
		n, err := unix.Fgetxattr(fd, name, buf[:])
		if err != nil || n <= 0 {
			continue
		}
		if saved == nil {
			saved = make(map[string][]byte, len(guestMetaXattrs))
		}
		saved[name] = append([]byte(nil), buf[:n]...)
	}
	return saved
}

func syncSpringBoardIslandFill(root string, fill bool) error {
	return syncSpringBoardManagedPrefs(root, false, false, &fill, false)
}

func boolPtr(b bool) *bool { return &b }

func syncSpringBoardManagedPrefs(root string, setLockscreen, lockscreen bool, fill *bool, disableHomeDoublePress bool) error {
	path := filepath.Join(root, springBoardManagedRelPath)
	info, err := os.Lstat(path)
	if err != nil {
		if !os.IsNotExist(err) {
			return err
		}
		doc := map[string]any{}
		if setLockscreen {
			if !lockscreen {
				doc["SBDontLockEver"] = true
			}
		} else if fill != nil {
			doc["SBDontLockEver"] = true
		}
		if fill != nil && *fill {
			doc[islandFillKey] = true
		}
		if disableHomeDoublePress {
			doc[disableHomeDoublePressKey] = true
		}
		if len(doc) == 0 {
			return nil
		}
		if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
			return err
		}
		data, err := plist.Marshal(doc, plist.BinaryFormat)
		if err != nil {
			return err
		}
		return writeFileAtomicMode(path, data, 0o644)
	}
	if !info.Mode().IsRegular() {
		return fmt.Errorf("%s: not a regular file", springBoardManagedRelPath)
	}
	f, err := os.OpenFile(path, os.O_RDONLY|unix.O_NOFOLLOW, 0)
	if err != nil {
		return err
	}
	finfo, err := f.Stat()
	if err != nil {
		f.Close()
		return err
	}
	if !finfo.Mode().IsRegular() {
		f.Close()
		return fmt.Errorf("%s: not a regular file", springBoardManagedRelPath)
	}
	xattrs := readGuestMetaXattrs(int(f.Fd()))
	raw, err := io.ReadAll(f)
	f.Close()
	if err != nil {
		return err
	}
	var rootVal any
	format, err := plist.Unmarshal(raw, &rootVal)
	if err != nil {
		return fmt.Errorf("%s: %w", springBoardManagedRelPath, err)
	}
	doc, ok := rootVal.(map[string]any)
	if !ok {
		return fmt.Errorf("%s: not a dictionary", springBoardManagedRelPath)
	}
	_, hasFill := doc[islandFillKey]
	changed := false
	if setLockscreen {
		if plain, _ := doc["SBDisallowGlassTime"].(bool); plain {
			delete(doc, "SBDisallowGlassTime")
			changed = true
		}
		if lockscreen {
			if _, ok := doc["SBDontLockEver"]; ok {
				delete(doc, "SBDontLockEver")
				changed = true
			}
		} else if v, ok := doc["SBDontLockEver"].(bool); !ok || !v {
			doc["SBDontLockEver"] = true
			changed = true
		}
	} else if fill != nil && (len(doc) == 0 || (len(doc) == 1 && hasFill)) {
		doc["SBDontLockEver"] = true
		changed = true
	}
	if fill != nil && *fill {
		if v, ok := doc[islandFillKey].(bool); !ok || !v {
			doc[islandFillKey] = true
			changed = true
		}
	} else if fill != nil && hasFill {
		delete(doc, islandFillKey)
		changed = true
	}
	if disableHomeDoublePress {
		if v, ok := doc[disableHomeDoublePressKey].(bool); !ok || !v {
			doc[disableHomeDoublePressKey] = true
			changed = true
		}
	}
	if !changed {
		return nil
	}
	if len(doc) == 0 {
		if err := os.Remove(path); err != nil && !os.IsNotExist(err) {
			return err
		}
		return nil
	}
	if format != plist.BinaryFormat && format != plist.XMLFormat {
		format = plist.BinaryFormat
	}
	data, err := plist.Marshal(doc, format)
	if err != nil {
		return err
	}
	mode := finfo.Mode().Perm()
	if mode == 0 {
		mode = 0o644
	}
	return writeFileAtomicWithXattrs(path, data, mode, xattrs)
}

func dataCmd(args []string) error {
	fl := flag.NewFlagSet("data", flag.ExitOnError)
	root := fl.String("root", "", "the root")
	ikernel := fl.String("ikernel", "", "ikernel, which runs the firmware's newfs_apfs for the disk")
	lockscreen := fl.Bool("lockscreen", false, "keep the phone's lock screen")
	islandFill := fl.String("island-fill", "no", "yes, no, or keep: draw the idle Dynamic Island pill in SpringBoard")
	fl.Parse(args)
	if *root == "" || fl.NArg() != 0 {
		usage()
	}
	if *islandFill != "yes" && *islandFill != "no" && *islandFill != "keep" {
		usage()
	}
	if b, err := os.ReadFile(filepath.Join(*root, "System/Library/CoreServices/SystemVersion.plist")); err == nil &&
		bytes.Contains(b, []byte("macOS")) {
		if err := prepareMacOSData(*root); err != nil {
			return err
		}
		clearSetAside(*root)
		return nil
	}
	if *ikernel == "" {
		usage()
	}
	if err := prepareData(*root, *ikernel, *lockscreen, *islandFill); err != nil {
		return err
	}
	clearSetAside(*root)
	return nil
}

func ensureTVNoAutoSleep(root string) error {
	if _, err := os.Stat(filepath.Join(root, "System/Library/CoreServices/BreadBoard.app")); err == nil {
		return nil
	} else if !errors.Is(err, os.ErrNotExist) {
		return err
	}
	path := filepath.Join(root, "private/var/mobile/Library/Preferences/com.apple.PineBoard.plist")
	doc := map[string]any{}
	var info os.FileInfo
	var xattrs map[string][]byte
	linfo, lerr := os.Lstat(path)
	if lerr == nil {
		if linfo.Mode()&os.ModeSymlink != 0 {
			return fmt.Errorf("refusing symlink at %s", path)
		}
		f, err := os.Open(path)
		if err != nil {
			return err
		}
		info, err = f.Stat()
		if err != nil {
			f.Close()
			return err
		}
		xattrs = readGuestMetaXattrs(int(f.Fd()))
		raw, err := io.ReadAll(f)
		f.Close()
		if err != nil {
			return err
		}
		if _, err := plist.Unmarshal(raw, &doc); err != nil {
			fmt.Fprintf(os.Stderr, "fwprep: skipping malformed %s: %v\n", path, err)
			return nil
		}
		if doc == nil {
			fmt.Fprintf(os.Stderr, "fwprep: skipping non-dictionary %s\n", path)
			return nil
		}
		if _, exists := doc["SleepTimeoutInSeconds"]; exists {
			return nil
		}
	} else if !errors.Is(lerr, os.ErrNotExist) {
		return lerr
	}
	doc["SleepTimeoutInSeconds"] = -1
	data, err := plist.Marshal(doc, plist.BinaryFormat)
	if err != nil {
		return err
	}
	if info != nil {
		return writeFileAtomicWithXattrs(path, data, info.Mode().Perm(), xattrs)
	}
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		return err
	}
	return writeFileAtomic(path, data)
}

func seedScreenRecording(root string) {
	if err := seedRecordingCodec(root); err != nil {
		fmt.Fprintf(os.Stderr, "fwprep: cannot set the screen recording codec: %v\n", err)
	}
}

const replayKitFlags = "private/var/preferences/FeatureFlags/Domain/ReplayKit.plist"

func seedRecordingCodec(root string) error {
	guest, err := os.OpenRoot(root)
	if err != nil {
		return err
	}
	defer guest.Close()
	flags := map[string]any{}
	mode := os.FileMode(0644)
	var meta map[string][]byte
	info, err := guest.Lstat(replayKitFlags)
	if err == nil {
		if !info.Mode().IsRegular() {
			return fmt.Errorf("unexpected file type at %s", replayKitFlags)
		}
		mode = info.Mode().Perm()
		src, err := guest.OpenFile(replayKitFlags, os.O_RDONLY|unix.O_NOFOLLOW, 0)
		if err != nil {
			return err
		}
		b, err := io.ReadAll(src)
		meta = readGuestMetaXattrs(int(src.Fd()))
		src.Close()
		if err != nil {
			return err
		}
		var doc any
		if _, err := plist.Unmarshal(b, &doc); err != nil {
			return err
		}
		var ok bool
		flags, ok = doc.(map[string]any)
		if !ok || flags == nil {
			return fmt.Errorf("%s: expected a dictionary", replayKitFlags)
		}
		if _, ok := flags["recordingHEVC"]; ok {
			return nil
		}
	} else if !os.IsNotExist(err) {
		return err
	}
	flags["recordingHEVC"] = map[string]any{"Enabled": false}
	b, err := plist.Marshal(flags, plist.XMLFormat)
	if err != nil {
		return err
	}
	if err := guest.MkdirAll(filepath.Dir(replayKitFlags), 0755); err != nil {
		return err
	}
	id, err := randomUUID()
	if err != nil {
		return err
	}
	tmp := replayKitFlags + "." + id
	f, err := guest.OpenFile(tmp, os.O_CREATE|os.O_EXCL|os.O_WRONLY, mode)
	if err != nil {
		return err
	}
	defer guest.Remove(tmp)
	if err := f.Chmod(mode); err != nil {
		f.Close()
		return err
	}
	for name, value := range meta {
		if err := unix.Fsetxattr(int(f.Fd()), name, value, 0); err != nil {
			f.Close()
			return err
		}
	}
	_, writeErr := f.Write(b)
	if err := errors.Join(writeErr, f.Close()); err != nil {
		return err
	}
	return guest.Rename(tmp, replayKitFlags)
}

func seedWatchRestore(root string) error {
	if !isWatch(root) {
		return nil
	}
	dir := filepath.Join(root, "private/var/mobile/Library/Preferences")
	path := filepath.Join(dir, "com.apple.pairedsync.plist")
	if _, err := os.Lstat(path); !os.IsNotExist(err) {
		return err
	}
	var setup struct{ ForceNoBuddy, SetupDone bool }
	b, err := os.ReadFile(filepath.Join(dir, "com.apple.nanobuddy.plist"))
	if err != nil || len(b) == 0 {
		return nil
	}
	if _, err := plist.Unmarshal(b, &setup); err != nil || !setup.ForceNoBuddy || !setup.SetupDone {
		return nil
	}
	b, err = plist.Marshal(map[string]any{
		"PSYWatchSyncState": map[string]any{"version": 1, "syncProgressState": 3, "globalProgress": 1.0},
	}, plist.BinaryFormat)
	if err != nil {
		return err
	}
	return writeFileAtomic(path, b)
}

const tvAudioTuningsDir = "Library/Audio/Tunings"

func disableTVEnhanceDialogue(root string) error {
	if !isTV(root) {
		return nil
	}
	guest, err := os.OpenRoot(root)
	if err != nil {
		return err
	}
	defer guest.Close()
	info, err := guest.Lstat(tvAudioTuningsDir)
	if errors.Is(err, os.ErrNotExist) {
		return nil
	}
	if err != nil {
		return err
	}
	if !info.IsDir() {
		return nil
	}
	dir, err := guest.Open(tvAudioTuningsDir)
	if err != nil {
		return err
	}
	entries, err := dir.ReadDir(-1)
	dir.Close()
	if err != nil {
		return err
	}
	for _, entry := range entries {
		if !entry.IsDir() {
			continue
		}
		target := filepath.Join(tvAudioTuningsDir, entry.Name(), "EnhanceDialogue")
		ti, err := guest.Lstat(target)
		if errors.Is(err, os.ErrNotExist) {
			continue
		}
		if err != nil {
			return err
		}
		if ti.Mode()&os.ModeSymlink != 0 {
			return fmt.Errorf("unexpected symlink at %s", target)
		}
		if err := guest.RemoveAll(target); err != nil {
			return err
		}
	}
	return nil
}
