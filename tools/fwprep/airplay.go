// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"os"
	"path/filepath"

	"github.com/blacktop/go-plist"
)

const airplayClockKey = "forceAirPlay2NTP"

func seedAirPlayClock(root string) error {
	path := filepath.Join(root, "private/var/mobile/Library/Preferences/com.apple.airplay.plist")
	if raw, err := os.ReadFile(path); err == nil {
		prefs := map[string]any{}
		if _, err := plist.Unmarshal(raw, &prefs); err == nil {
			if _, ok := prefs[airplayClockKey]; ok {
				return nil
			}
		}
	} else if !os.IsNotExist(err) {
		return err
	}
	return mergePlist(path, map[string]any{airplayClockKey: 1})
}
