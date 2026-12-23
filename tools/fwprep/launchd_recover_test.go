// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"os"
	"path/filepath"
	"testing"
)





func TestPruneLaunchdCacheRecoversFromZeroedOrig(t *testing.T) {
	root := t.TempDir()
	xpc := filepath.Join(root, "System/Library/xpc")
	if err := os.MkdirAll(xpc, 0o755); err != nil {
		t.Fatal(err)
	}
	cache := filepath.Join(xpc, "launchd.plist")
	if err := writePlist(cache, map[string]any{
		"LaunchDaemons": map[string]any{
			"/System/Library/LaunchDaemons/com.apple.chronod.plist": map[string]any{
				"Label":        "com.apple.chronod",
				"RunAtLoad":    true,
				"MachServices": map[string]any{"com.apple.chronoservices": true},
			},
		},
		"AppExtensions": map[string]any{},
	}); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(cache+".orig", make([]byte, 8192), 0o644); err != nil {
		t.Fatal(err)
	}

	if err := pruneLaunchdCache(root); err != nil {
		t.Fatalf("prune with a zeroed .orig and a whole cache: %v", err)
	}
	if !validBinaryPlist(cache) {
		t.Fatal("launchd.plist is not a valid binary plist after the prune")
	}
	if !validBinaryPlist(cache + ".orig") {
		t.Fatal("launchd.plist.orig was not made whole again")
	}

	if err := pruneLaunchdCache(root); err != nil {
		t.Fatalf("second prune: %v", err)
	}


	for _, path := range []string{cache, cache + ".orig"} {
		if err := os.WriteFile(path, make([]byte, 8192), 0o644); err != nil {
			t.Fatal(err)
		}
	}
	if err := pruneLaunchdCache(root); err == nil {
		t.Fatal("expected an error when both launchd.plist and .orig are unreadable")
	}
}
