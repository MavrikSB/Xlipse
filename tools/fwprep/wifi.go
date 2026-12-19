// SPDX-License-Identifier: GPL-3.0-or-later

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

const (
	wifiServiceID  = "dev.idroid.en0"
	scPrefsRelPath = "private/var/preferences/SystemConfiguration/preferences.plist"
)

func wifiCmd(args []string) error {
	fl := flag.NewFlagSet("wifi", flag.ExitOnError)
	root := fl.String("root", "", "the root")
	remove := fl.Bool("remove", false, "remove the dev.idroid.en0 Wi-Fi service")
	fl.Parse(args)
	if *root == "" || fl.NArg() != 0 {
		usage()
	}
	return syncWifiService(*root, !*remove)
}

func syncWifiService(root string, enable bool) error {
	path := filepath.Join(root, scPrefsRelPath)
	raw, err := os.ReadFile(path)
	if err != nil {
		if os.IsNotExist(err) {
			return nil
		}
		return err
	}
	doc := map[string]any{}
	if _, err := plist.Unmarshal(raw, &doc); err != nil {
		if len(raw) > 0 && allZero(raw) {
			if renameErr := os.Rename(path, path+".corrupt"); renameErr != nil {
				return fmt.Errorf("read %s: %w", scPrefsRelPath, err)
			}
			fmt.Fprintf(os.Stderr, "fwprep: %s was zero-filled; kept as %s.corrupt\n",
				scPrefsRelPath, filepath.Base(scPrefsRelPath))
			return nil
		}
		return fmt.Errorf("read %s: %w", scPrefsRelPath, err)
	}
	curSet, _ := doc["CurrentSet"].(string)
	if !strings.HasPrefix(curSet, "/Sets/") {
		return nil
	}
	setID := strings.TrimPrefix(curSet, "/Sets/")
	if setID == "" {
		return nil
	}
	sets, _ := doc["Sets"].(map[string]any)
	set, _ := sets[setID].(map[string]any)
	if set == nil {
		return nil
	}

	changed := false
	services, _ := doc["NetworkServices"].(map[string]any)
	if services == nil && enable {
		services = map[string]any{}
		doc["NetworkServices"] = services
		changed = true
	}
	netMap, _ := set["Network"].(map[string]any)
	if netMap == nil && enable {
		netMap = map[string]any{}
		set["Network"] = netMap
		changed = true
	}

	if enable {
		svc, _ := services[wifiServiceID].(map[string]any)
		if svc == nil {
			svc = map[string]any{}
			services[wifiServiceID] = svc
			changed = true
		}
		iface, _ := svc["Interface"].(map[string]any)
		if iface == nil {
			iface = map[string]any{}
			svc["Interface"] = iface
			changed = true
		}
		for key, value := range map[string]string{
			"DeviceName": "en0",
			"Hardware":   "AirPort",
			"Type":       "Ethernet",
		} {
			if iface[key] != value {
				iface[key] = value
				changed = true
			}
		}
		for _, entry := range []map[string]any{svc, iface} {
			if _, exists := entry["UserDefinedName"]; !exists {
				entry["UserDefinedName"] = "Wi-Fi"
				changed = true
			}
		}

		setSvc, _ := netMap["Service"].(map[string]any)
		if setSvc == nil {
			setSvc = map[string]any{}
			netMap["Service"] = setSvc
			changed = true
		}
		wantLink := map[string]any{"__LINK__": "/NetworkServices/" + wifiServiceID}
		if !reflect.DeepEqual(setSvc[wifiServiceID], wantLink) {
			setSvc[wifiServiceID] = wantLink
			changed = true
		}

		global, _ := netMap["Global"].(map[string]any)
		if global == nil {
			global = map[string]any{}
			netMap["Global"] = global
			changed = true
		}
		ipv4, _ := global["IPv4"].(map[string]any)
		if ipv4 == nil {
			ipv4 = map[string]any{}
			global["IPv4"] = ipv4
			changed = true
		}
		curOrder, _ := ipv4["ServiceOrder"].([]any)
		if proxies, found := primaryServiceProxies(services, curOrder); found &&
			!reflect.DeepEqual(svc["Proxies"], proxies) {
			svc["Proxies"] = clonePlistValue(proxies)
			changed = true
		}
		newOrder := make([]any, 0, len(curOrder)+1)
		newOrder = append(newOrder, wifiServiceID)
		for _, item := range curOrder {
			if s, ok := item.(string); ok && s == wifiServiceID {
				continue
			}
			newOrder = append(newOrder, item)
		}
		if !reflect.DeepEqual(curOrder, newOrder) {
			ipv4["ServiceOrder"] = newOrder
			changed = true
		}
	} else {
		if services != nil {
			if _, ok := services[wifiServiceID]; ok {
				delete(services, wifiServiceID)
				changed = true
			}
		}
		if netMap != nil {
			if setSvc, _ := netMap["Service"].(map[string]any); setSvc != nil {
				if _, ok := setSvc[wifiServiceID]; ok {
					delete(setSvc, wifiServiceID)
					changed = true
				}
			}
			if global, _ := netMap["Global"].(map[string]any); global != nil {
				if ipv4, _ := global["IPv4"].(map[string]any); ipv4 != nil {
					if curOrder, _ := ipv4["ServiceOrder"].([]any); len(curOrder) > 0 {
						newOrder := make([]any, 0, len(curOrder))
						for _, item := range curOrder {
							if s, ok := item.(string); ok && s == wifiServiceID {
								continue
							}
							newOrder = append(newOrder, item)
						}
						if len(newOrder) != len(curOrder) {
							ipv4["ServiceOrder"] = newOrder
							changed = true
						}
					}
				}
			}
		}
	}

	if !changed {
		return nil
	}
	out, err := plist.Marshal(doc, plist.BinaryFormat)
	if err != nil {
		return fmt.Errorf("marshal %s: %w", scPrefsRelPath, err)
	}
	st, err := os.Stat(path)
	if err != nil {
		return err
	}
	return writeFileAtomicMode(path, out, st.Mode().Perm())
}

func primaryServiceProxies(services map[string]any, order []any) (map[string]any, bool) {
	for _, item := range order {
		id, ok := item.(string)
		if !ok || id == wifiServiceID {
			continue
		}
		svc, _ := services[id].(map[string]any)
		if svc == nil {
			continue
		}
		iface, _ := svc["Interface"].(map[string]any)
		if iface == nil || iface["DeviceName"] != "en0" {
			continue
		}
		proxies, ok := svc["Proxies"].(map[string]any)
		return proxies, ok
	}
	return nil, false
}

func clonePlistValue(value any) any {
	switch v := value.(type) {
	case map[string]any:
		out := make(map[string]any, len(v))
		for key, item := range v {
			out[key] = clonePlistValue(item)
		}
		return out
	case []any:
		out := make([]any, len(v))
		for i, item := range v {
			out[i] = clonePlistValue(item)
		}
		return out
	default:
		return value
	}
}
