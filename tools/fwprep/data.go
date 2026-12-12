// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"flag"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"time"

	"github.com/blacktop/go-plist"
)

func prepareData(root, ikernel string, lockscreen bool) error {
	v := filepath.Join(root, "private/var")
	if err := os.MkdirAll(filepath.Join(root, "private/xarts"), 0o755); err != nil {
		return err
	}
	if err := touch(filepath.Join(root, "private/xarts/6B0E3C9A-1D27-4F2A-9C11-D27A00000001.gl")); err != nil {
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
	}
	managed := filepath.Join(v, "Managed Preferences/mobile")
	if err := os.MkdirAll(managed, 0o755); err != nil {
		return err
	}
	if lockscreen {
		os.Remove(filepath.Join(managed, "com.apple.springboard.plist"))
	} else if err := writePlist(filepath.Join(managed, "com.apple.springboard.plist"), map[string]any{"SBDontLockEver": true}); err != nil {
		return err
	}
	if err := writePlist(filepath.Join(managed, ".GlobalPreferences.plist"), map[string]any{"CAEnableDeepFramebuffer": false}); err != nil {
		return err
	}
	if err := stageSystemApps(root); err != nil {
		return err
	}
	if err := markMigrated(root, v); err != nil {
		return err
	}
	if err := pruneLaunchdCache(root); err != nil {
		return err
	}
	if err := ensureOwnJobs(root); err != nil {
		return err
	}
	return disableDaemons(filepath.Join(v, "db/com.apple.xpc.launchd"), isWatch(root))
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

func stageSystemApps(root string) error {
	staged := filepath.Join(root, "private/var/staged_system_apps")
	pruned := filepath.Join(staged, ".pruned")
	apps := filepath.Join(root, "Applications")

	if entries, err := os.ReadDir(staged); err == nil {
		for _, e := range entries {
			if !strings.HasSuffix(e.Name(), ".app") {
				continue
			}
			src := filepath.Join(staged, e.Name())
			dstDir := apps
			if prunedPosterApps[e.Name()] {
				dstDir = pruned
			}
			if err := moveReplace(src, filepath.Join(dstDir, e.Name())); err != nil {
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
	return nil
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
	if info, err := os.Stat(image); err == nil && info.Size() > 0 {
		return nil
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
	magic := make([]byte, 4)
	if g, e := os.Open(image); e == nil {
		g.ReadAt(magic, 32)
		g.Close()
	}
	if string(magic) != "NXSB" {
		os.Remove(image)
		return fmt.Errorf("newfs_apfs did not format disk0s1 (%v): %s", err, lastLines(out, 10))
	}
	return nil
}

func disableDaemons(dir string, watch bool) error {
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
	for _, label := range disabledLabels(watch) {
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

func dataCmd(args []string) error {
	fl := flag.NewFlagSet("data", flag.ExitOnError)
	root := fl.String("root", "", "the root")
	ikernel := fl.String("ikernel", "", "ikernel, which runs the firmware's newfs_apfs for the disk")
	lockscreen := fl.Bool("lockscreen", false, "keep the phone's lock screen")
	fl.Parse(args)
	if *root == "" || fl.NArg() != 0 {
		usage()
	}
	if b, err := os.ReadFile(filepath.Join(*root, "System/Library/CoreServices/SystemVersion.plist")); err == nil &&
		bytes.Contains(b, []byte("macOS")) {
		return prepareMacOSData(*root)
	}
	if *ikernel == "" {
		usage()
	}
	return prepareData(*root, *ikernel, *lockscreen)
}
