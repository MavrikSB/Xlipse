// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"fmt"
	"os"
	"path/filepath"
	"reflect"
	"sort"
	"strings"

	"github.com/blacktop/go-plist"
)

const (
	packageJobDir = "/var/jb/Library/LaunchDaemons"
	packageJobKey = "/System/Library/LaunchDaemons/dev.idroid.package."
	packageJobMaxSize = 1 << 20
)

var packageJobsLeftOut = map[string]string{
	"us.diatr.shshd": "it saves a device's signing tickets, and this is not one",
}

func isPackageJobKey(key string) bool {
	return strings.HasPrefix(key, packageJobKey)
}

func packageJobs(root string) map[string]map[string]any {
	jobs := map[string]map[string]any{}
	dir := filepath.Join(root, "private", packageJobDir)
	entries, err := os.ReadDir(dir)
	if err != nil {
		return jobs
	}
	for _, e := range entries {
		name := e.Name()
		if !strings.HasSuffix(name, ".plist") {
			continue
		}
		job, err := readPackageJob(filepath.Join(dir, name))
		if err != nil {
			fmt.Printf("package job %s left out: %v\n", name, err)
			continue
		}
		jobs[packageJobKey+name] = job
	}
	return jobs
}

func readPackageJob(path string) (map[string]any, error) {
	st, err := os.Lstat(path)
	if err != nil {
		return nil, err
	}
	if !st.Mode().IsRegular() || st.Size() > packageJobMaxSize {
		return nil, fmt.Errorf("not a job's file")
	}
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	var job map[string]any
	if _, err := plist.Unmarshal(raw, &job); err != nil {
		return nil, fmt.Errorf("not a property list: %w", err)
	}
	label, _ := job["Label"].(string)
	if label == "" {
		return nil, fmt.Errorf("no Label")
	}
	if why, out := packageJobsLeftOut[label]; out {
		return nil, fmt.Errorf("%s", why)
	}
	program, _ := job["Program"].(string)
	if args, _ := job["ProgramArguments"].([]any); program == "" && len(args) > 0 {
		program, _ = args[0].(string)
	}
	if !strings.HasPrefix(program, "/") {
		return nil, fmt.Errorf("no program with an absolute path")
	}
	if disabled, _ := job["Disabled"].(bool); disabled {
		return nil, fmt.Errorf("Disabled")
	}
	return job, nil
}

func syncPackageJobs(root string, enable bool) error {
	cachePath := filepath.Join(root, "System/Library/xpc/launchd.plist")
	raw, err := os.ReadFile(cachePath)
	if os.IsNotExist(err) {
		return nil
	}
	if err != nil {
		return fmt.Errorf("read launchd.plist: %w", err)
	}
	var found map[string]map[string]any
	if enable {
		found = packageJobs(root)
	}
	if len(found) == 0 && !bytes.Contains(raw, []byte(packageJobKey)) && !bytes.Contains(raw, utf16BE(packageJobKey)) {
		return nil
	}
	var doc map[string]any
	if _, err := plist.Unmarshal(raw, &doc); err != nil {
		return fmt.Errorf("unmarshal launchd.plist: %w", err)
	}
	lds, ok := doc["LaunchDaemons"].(map[string]any)
	if !ok {
		return fmt.Errorf("launchd.plist has no LaunchDaemons")
	}

	have := map[string]any{}
	labels, services := map[string]string{}, map[string]string{}
	for key, rawJob := range lds {
		if isPackageJobKey(key) {
			have[key] = rawJob
			continue
		}
		job, _ := rawJob.(map[string]any)
		label, _ := job["Label"].(string)
		labels[label] = label
		for service := range machServices(job) {
			services[service] = label
		}
	}

	want := map[string]any{}
	if len(found) > 0 {
		keys := make([]string, 0, len(found))
		for key := range found {
			keys = append(keys, key)
		}
		sort.Strings(keys)
		for _, key := range keys {
			job := found[key]
			label := job["Label"].(string)
			if owner, taken := labels[label]; taken {
				fmt.Printf("package job %s left out: the label %s is %s's\n", packageJobFile(key), label, ownerOf(owner, label))
				continue
			}
			conflict := ""
			for service := range machServices(job) {
				if owner, taken := services[service]; taken {
					conflict = fmt.Sprintf("the Mach service %s is %s's", service, owner)
					break
				}
			}
			if conflict != "" {
				fmt.Printf("package job %s left out: %s\n", packageJobFile(key), conflict)
				continue
			}
			labels[label] = packageJobFile(key)
			for service := range machServices(job) {
				services[service] = label
			}
			want[key] = job
			fmt.Printf("package job %s: %s\n", packageJobFile(key), label)
		}
	}

	if reflect.DeepEqual(have, want) {
		return nil
	}
	for key := range have {
		delete(lds, key)
	}
	for key, job := range want {
		lds[key] = job
	}
	out, err := plist.Marshal(doc, plist.BinaryFormat)
	if err != nil {
		return fmt.Errorf("marshal launchd.plist: %w", err)
	}
	if err := writeLaunchdCache(cachePath, out); err != nil {
		return err
	}
	return nil
}

func utf16BE(ascii string) []byte {
	out := make([]byte, 0, 2*len(ascii))
	for i := 0; i < len(ascii); i++ {
		out = append(out, 0, ascii[i])
	}
	return out
}

func packageJobFile(key string) string {
	return strings.TrimPrefix(key, packageJobKey)
}

func ownerOf(owner, label string) string {
	if owner == label {
		return "the system"
	}
	return owner
}

func machServices(job map[string]any) map[string]any {
	services, _ := job["MachServices"].(map[string]any)
	return services
}

const tweakDaemonsPath = "System/Library/Caches/idroid/tweak-daemons"

const (
	tweakDaemonsMax     = 64
	tweakDaemonNameSize = 48
)

func tweakDaemons(root string) []string {
	seen := map[string]bool{}
	for _, dir := range []string{"usr/lib/TweakInject", "Library/MobileSubstrate/DynamicLibraries"} {
		dir = filepath.Join(root, "private/var/jb", dir)
		entries, err := os.ReadDir(dir)
		if err != nil {
			continue
		}
		for _, e := range entries {
			name, ok := strings.CutSuffix(e.Name(), ".plist")
			if !ok {
				continue
			}
			if _, err := os.Stat(filepath.Join(dir, name+".dylib")); err != nil {
				continue
			}
			st, err := os.Lstat(filepath.Join(dir, e.Name()))
			if err != nil || !st.Mode().IsRegular() || st.Size() > packageJobMaxSize {
				continue
			}
			raw, err := os.ReadFile(filepath.Join(dir, e.Name()))
			if err != nil {
				continue
			}
			var doc map[string]any
			if _, err := plist.Unmarshal(raw, &doc); err != nil {
				fmt.Printf("tweak %s: its filter is not a property list: %v\n", name, err)
				continue
			}
			filter, _ := doc["Filter"].(map[string]any)
			executables, _ := filter["Executables"].([]any)
			for _, x := range executables {
				exe, _ := x.(string)
				if exe == "" || strings.ContainsAny(exe, "/\n\r\x00") || len(exe) >= tweakDaemonNameSize ||
					exe == "launchd" || strings.HasPrefix(exe, "idroid-") {
					continue
				}
				if !seen[exe] {
					fmt.Printf("tweak %s: asks for %s\n", name, exe)
				}
				seen[exe] = true
			}
		}
	}
	names := make([]string, 0, len(seen))
	for name := range seen {
		names = append(names, name)
	}
	sort.Strings(names)
	if len(names) > tweakDaemonsMax {
		fmt.Printf("tweaks ask for %d daemons: only the first %d are listed\n", len(names), tweakDaemonsMax)
		names = names[:tweakDaemonsMax]
	}
	return names
}

func syncTweakDaemons(root string, enable bool) error {
	path := filepath.Join(root, tweakDaemonsPath)
	var want []byte
	if enable {
		if names := tweakDaemons(root); len(names) > 0 {
			want = []byte(strings.Join(names, "\n") + "\n")
		}
	}
	have, err := os.ReadFile(path)
	if err != nil && !os.IsNotExist(err) {
		return err
	}
	if string(have) == string(want) && (err == nil) == (want != nil) {
		return nil
	}
	if want == nil {
		return os.Remove(path)
	}
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		return err
	}
	return writeFileAtomic(path, want)
}
