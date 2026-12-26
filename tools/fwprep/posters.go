// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"errors"
	"fmt"
	"io/fs"
	"os"
	"path/filepath"
	"strings"
)

const (
	brokenPostersDir  = "private/var/mobile/Library/iDroidBrokenPosters"
	clockPosterID     = "com.apple.ClockPoster.ClockPosterExtension"
	ambientPosterRole = "PRPosterRoleAmbient"
	posterRoleFile    = "com.apple.posterkit.role.identifier"
	posterDescIDFile  = "com.apple.posterkit.provider.descriptor.identifier"
)

func quarantineBrokenPosters(root string) error {
	found, err := fs.Glob(os.DirFS(root), "private/var/mobile/Library/Application Support/"+
		"PRBPosterExtensionDataStore/*/Extensions/"+clockPosterID+"/configurations/*")
	if err != nil {
		return err
	}
	var failed []error
	for _, rel := range found {
		dir := filepath.Join(root, filepath.FromSlash(rel))
		role, err := os.ReadFile(filepath.Join(dir, posterRoleFile))
		if err != nil && !os.IsNotExist(err) {
			continue
		}
		if err == nil && strings.TrimSpace(string(role)) != ambientPosterRole {
			continue
		}
		if info, err := os.Stat(filepath.Join(dir, "versions")); err != nil || !info.IsDir() {
			continue
		}
		id, err := os.ReadFile(filepath.Join(dir, posterDescIDFile))
		if err == nil && len(id) > 0 {
			continue
		}
		if err != nil && !os.IsNotExist(err) {
			failed = append(failed, err)
			continue
		}
		if err := moveAsideBrokenPoster(root, dir); err != nil {
			failed = append(failed, err)
			continue
		}
		fmt.Println("moved aside StandBy poster without a descriptor identifier:", filepath.Base(dir))
	}
	return errors.Join(failed...)
}

func moveAsideBrokenPoster(root, dir string) error {
	base := filepath.Join(root, brokenPostersDir, filepath.Base(dir))
	dst := base
	for n := 2; ; n++ {
		if _, err := os.Lstat(dst); os.IsNotExist(err) {
			break
		} else if err != nil {
			return err
		}
		dst = fmt.Sprintf("%s.%d", base, n)
	}
	return moveReplace(dir, dst)
}
