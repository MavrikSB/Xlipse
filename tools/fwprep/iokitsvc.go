// SPDX-License-Identifier: GPL-3.0-or-later

package main


import (
	"bytes"
	"fmt"
	"os"
	"path/filepath"
	"sort"
	"strings"

	"github.com/blacktop/go-plist"
)

const (
	packageServiceDir   = "/var/jb/Library/idroid/IOKitServices"
	packageServicesPath = "System/Library/Caches/idroid/package-services.bin"
	packageServiceMaxSize = 256 << 10
	packageServiceMaxName = 127
	packageServiceMaxPath = 100
)

var packageServiceOwnKeys = map[string]bool{
	"IOClass": true, "IOProviderClass": true, "IOMatchCategory": true, "IOUserClientClass": true,
}

type packageService struct {
	class, socket string
	props         vDict
	jobs          []string
}

func isClassName(s string) bool {
	if s == "" || len(s) > packageServiceMaxName {
		return false
	}
	for _, c := range s {
		if !(c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z' || c >= '0' && c <= '9' || c == '_' || c == '.' || c == '-') {
			return false
		}
	}
	return true
}

func registryValue(v any, depth int) (value, error) {
	if depth > 8 {
		return nil, fmt.Errorf("nested too deep")
	}
	switch x := v.(type) {
	case string:
		return vStr(x), nil
	case []byte:
		return vData(x), nil
	case bool:
		return vBool(x), nil
	case uint64:
		return vNum(x), nil
	case int64:
		return vNum(uint64(x)), nil
	case []any:
		out := vArray{}
		for _, item := range x {
			e, err := registryValue(item, depth+1)
			if err != nil {
				return nil, err
			}
			out = append(out, e)
		}
		return out, nil
	case map[string]any:
		keys := make([]string, 0, len(x))
		for k := range x {
			keys = append(keys, k)
		}
		sort.Strings(keys)
		out := vDict{}
		for _, k := range keys {
			e, err := registryValue(x[k], depth+1)
			if err != nil {
				return nil, fmt.Errorf("%s: %w", k, err)
			}
			out = append(out, kv{k, e})
		}
		return out, nil
	}
	return nil, fmt.Errorf("a value of a kind the registry does not have (%T)", v)
}

func readPackageService(path string) (*packageService, error) {
	st, err := os.Lstat(path)
	if err != nil {
		return nil, err
	}
	if !st.Mode().IsRegular() || st.Size() > packageServiceMaxSize {
		return nil, fmt.Errorf("not a manifest's file")
	}
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	var doc map[string]any
	if _, err := plist.Unmarshal(raw, &doc); err != nil {
		return nil, fmt.Errorf("not a property list: %w", err)
	}
	class, _ := doc["IOClass"].(string)
	if !isClassName(class) {
		return nil, fmt.Errorf("no IOClass that is a class's name")
	}
	client, there := doc["IOUserClientClass"].(string)
	if !there {
		client = class + "UserClient"
	}
	if !isClassName(client) {
		return nil, fmt.Errorf("IOUserClientClass is not a class's name")
	}
	socket, _ := doc["Socket"].(string)
	if !strings.HasPrefix(socket, "/var/jb/") || len(socket) > packageServiceMaxPath ||
		filepath.Clean(socket) != socket || strings.ContainsRune(socket, 0) {
		return nil, fmt.Errorf("no Socket that is a path under /var/jb")
	}
	props := vDict{{"IOClass", vStr(class)}, {"IOProviderClass", vStr("IOResources")},
		{"IOMatchCategory", vStr(class)}, {"IOUserClientClass", vStr(client)}}
	if more, there := doc["Properties"]; there {
		dict, ok := more.(map[string]any)
		if !ok {
			return nil, fmt.Errorf("Properties is not a dictionary")
		}
		v, err := registryValue(dict, 0)
		if err != nil {
			return nil, fmt.Errorf("Properties: %w", err)
		}
		for _, e := range v.(vDict) {
			if packageServiceOwnKeys[e.k] {
				return nil, fmt.Errorf("Properties sets %s", e.k)
			}
			props = append(props, e)
		}
	}
	var jobs []string
	if list, there := doc["LaunchDaemons"]; there {
		labels, ok := list.([]any)
		if !ok {
			return nil, fmt.Errorf("LaunchDaemons is not an array")
		}
		for _, l := range labels {
			label, ok := l.(string)
			if !ok || label == "" {
				return nil, fmt.Errorf("LaunchDaemons has what is not a label")
			}
			jobs = append(jobs, label)
		}
	}
	return &packageService{class: class, socket: socket, props: props, jobs: jobs}, nil
}

func packageServices(root string) []*packageService {
	dir := filepath.Join(root, "private", packageServiceDir)
	entries, err := os.ReadDir(dir)
	if err != nil {
		return nil
	}
	var out []*packageService
	classes := map[string]string{}
	for _, e := range entries {
		name := e.Name()
		if !strings.HasSuffix(name, ".plist") {
			continue
		}
		svc, err := readPackageService(filepath.Join(dir, name))
		if err != nil {
			fmt.Printf("package service %s left out: %v\n", name, err)
			continue
		}
		if first, taken := classes[svc.class]; taken {
			fmt.Printf("package service %s left out: the class %s is %s's\n", name, svc.class, first)
			continue
		}
		classes[svc.class] = name
		out = append(out, svc)
		fmt.Printf("package service %s: %s on %s\n", name, svc.class, svc.socket)
	}
	return out
}

func syncPackageServices(root string, enable bool) (map[string]bool, error) {
	path := filepath.Join(root, packageServicesPath)
	var want []byte
	restored := map[string]bool{}
	if enable {
		services := packageServices(root)
		disabled := map[string]bool{}
		for _, l := range disabledLabels(isWatch(root)) {
			disabled[l] = true
		}
		list := vArray{}
		for _, s := range services {
			list = append(list, vDict{{"class", vStr(s.class)}, {"socket", vStr(s.socket)}, {"props", s.props}})
			for _, label := range s.jobs {
				if !disabled[label] {
					fmt.Printf("package service %s: %s is not a job fwprep disables\n", s.class, label)
					continue
				}
				if !restored[label] {
					fmt.Printf("package service %s: brings back %s\n", s.class, label)
				}
				restored[label] = true
			}
		}
		if len(services) > 0 {
			want = serializeRegistry(vDict{{"services", list}})
		}
	}
	return restored, writePackageServices(path, want)
}

func writePackageServices(path string, want []byte) error {
	have, err := os.ReadFile(path)
	if err != nil && !os.IsNotExist(err) {
		return err
	}
	if want == nil {
		if os.IsNotExist(err) {
			return nil
		}
		return os.Remove(path)
	}
	if err == nil && bytes.Equal(have, want) {
		return nil
	}
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		return err
	}
	return writeFileAtomic(path, want)
}

func restoredOnDemand(job map[string]any) bool {
	before := len(job)
	delete(job, "RunAtLoad")
	delete(job, "KeepAlive")
	delete(job, "LaunchEvents")
	return len(job) != before
}

func syncRestoredJobs(root string, restored map[string]bool) error {
	cachePath := filepath.Join(root, "System/Library/xpc/launchd.plist")
	raw, err := os.ReadFile(cachePath)
	if os.IsNotExist(err) {
		return nil
	}
	if err != nil {
		return fmt.Errorf("read launchd.plist: %w", err)
	}
	if _, err := os.Stat(cachePath + ".orig"); err != nil {
		return nil
	}
	disabled := map[string]bool{}
	there := false
	for _, l := range disabledLabels(isWatch(root)) {
		disabled[l] = true
		there = there || bytes.Contains(raw, []byte(l))
	}
	if len(restored) == 0 && !there {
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
	changed := false
	have := map[string]bool{}
	for key, rawJob := range lds {
		job, _ := rawJob.(map[string]any)
		label, _ := job["Label"].(string)
		if !disabled[label] {
			continue
		}
		if restored[label] {
			if isPackageJobKey(key) {
				continue
			}
			if restoredOnDemand(job) {
				changed = true
			}
			have[label] = true
		} else {
			delete(lds, key)
			changed = true
		}
	}
	missing := false
	for label := range restored {
		missing = missing || !have[label]
	}
	if missing {
		origRaw, err := os.ReadFile(cachePath + ".orig")
		if err != nil {
			return fmt.Errorf("read launchd.plist.orig: %w", err)
		}
		var orig map[string]any
		if _, err := plist.Unmarshal(origRaw, &orig); err != nil {
			return fmt.Errorf("unmarshal launchd.plist.orig: %w", err)
		}
		origJobs, _ := orig["LaunchDaemons"].(map[string]any)
		for key, rawJob := range origJobs {
			job, _ := rawJob.(map[string]any)
			label, _ := job["Label"].(string)
			if !restored[label] || have[label] {
				continue
			}
			restoredOnDemand(job)
			lds[key] = job
			have[label] = true
			changed = true
		}
		for label := range restored {
			if !have[label] {
				fmt.Printf("launchd: the firmware has no job %s to bring back\n", label)
			}
		}
	}
	if !changed {
		return nil
	}
	out, err := plist.Marshal(doc, plist.BinaryFormat)
	if err != nil {
		return fmt.Errorf("marshal launchd.plist: %w", err)
	}
	return writeLaunchdCache(cachePath, out)
}
