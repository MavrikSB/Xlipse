// SPDX-License-Identifier: GPL-3.0-or-later

package main

import "golang.org/x/sys/unix"

const quarantineAttr = "com.apple.quarantine"
const noXattr = unix.ENOATTR

func publishApps(stage string, dir int, name string) error {
	return unix.RenameatxNp(unix.AT_FDCWD, stage, dir, name, unix.RENAME_EXCL)
}

func clearGuestModeXattr(path string) {}
