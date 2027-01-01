// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"fmt"
	"os"
	"path/filepath"
	"strings"

	"github.com/blacktop/go-plist"
)

const identityFile = "identity"

const phoneModel = "iPhone14,7"

var panels = map[string][3]int{
	visionDevice:        {1920, 1080, 264},
	"HomeAccessory17,1": {1088, 1088, 220},
	"AppleTV14,1":       {3840, 2160, 160},
	"Watch7,1":          {352, 430, 326}, "Watch7,3": {352, 430, 326},
	"Watch7,2": {396, 484, 326}, "Watch7,4": {396, 484, 326},
	"Watch7,5":       {410, 502, 338},
	"MacBookAir10,1": {2560, 1600, 227},
	"iPad14,1": {1488, 2266, 326}, "iPad14,2": {1488, 2266, 326},
}

var kernelVersions = map[string]string{
	"22G100": "Darwin Kernel Version 24.6.0: Tue Jul 15 21:54:59 PDT 2025; root:xnu-11417.140.69~16/RELEASE_ARM64_T8110",
}

func writeIdentity(dir string, dt *dtNode) error {
	path := filepath.Join(dir, identityFile)
	m, _ := dt.prop("model")
	model := cstr(m)
	var sv struct {
		ProductVersion      string
		ProductBuildVersion string
	}
	root := filepath.Join(dir, "../../../..")
	if b, err := os.ReadFile(filepath.Join(root, "System/Library/CoreServices/SystemVersion.plist")); err == nil {
		if _, err := plist.Unmarshal(b, &sv); err != nil {
			sv.ProductVersion, sv.ProductBuildVersion = "", ""
		}
	}
	kernel := kernelVersions[sv.ProductBuildVersion]
	if model == "" || (model == phoneModel && kernel == "") {
		if err := os.Remove(path); err != nil && !os.IsNotExist(err) {
			return err
		}
		return nil
	}
	c, _ := dt.prop("compatible")
	t, _ := dt.prop("target-type")
	lines := []string{"machine=" + model, "board=" + cstr(c), "target_type=" + cstr(t)}
	if strings.HasPrefix(model, "Watch") {
		lines = append(lines, "hostname=Apple-Watch")
	} else if model == visionDevice {
		lines = append(lines, "hostname=Apple-Vision-Pro")
	} else if model == "HomeAccessory17,1" {
		lines = append(lines, "hostname=HomeView")
	} else if strings.HasPrefix(model, "AppleTV") {
		lines = append(lines, "hostname=Apple-TV")
	} else if strings.HasPrefix(model, "Mac") {
		lines = append(lines, "hostname=Mac")
	}
	if strings.HasPrefix(model, "iPad") {
		lines = append(lines, "hostname=iPad")
	}
	if sv.ProductVersion != "" {
		lines = append(lines, "os_version="+sv.ProductVersion, "os_build="+sv.ProductBuildVersion)
	}
	if kernel != "" {
		lines = append(lines, "kern_version="+kernel)
	}
	if p, ok := panels[model]; ok {
		lines = append(lines, fmt.Sprintf("panel_width=%d", p[0]), fmt.Sprintf("panel_height=%d", p[1]),
			fmt.Sprintf("panel_ppi=%d", p[2]))
	}
	return writeFileAtomic(path, []byte(strings.Join(lines, "\n")+"\n"))
}
