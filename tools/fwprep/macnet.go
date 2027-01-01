// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"encoding/binary"
	"fmt"
	"net"
	"os"
	"path/filepath"
	"reflect"
	"strings"

	"github.com/blacktop/go-plist"
)

const (
	macSCPrefsRelPath = "Library/Preferences/SystemConfiguration/preferences.plist"
	macAutoIPv4Key = "dev.idroid.auto"
	macAutoDNSKey = "dev.idroid.auto-dns"
)

type macIPv4 struct {
	addr, mask, router net.IP
	dns                []string
}

func defaultMacIPv4Source() net.IP {
	c, err := net.Dial("udp4", "192.0.2.1:80")
	if err != nil {
		return nil
	}
	defer c.Close()
	addr, ok := c.LocalAddr().(*net.UDPAddr)
	if !ok {
		return nil
	}
	return addr.IP.To4()
}

func readMacIPv4(home string, ipv4Source func() net.IP) (*macIPv4, error) {
	raw, err := os.ReadFile(filepath.Join(home, "network-v4"))
	if err != nil {
		if os.IsNotExist(err) {
			return nil, nil
		}
		return nil, err
	}
	if len(raw)%16 != 0 {
		return nil, fmt.Errorf("network-v4 has %d trailing bytes", len(raw)%16)
	}
	var candidates, partial []macIPv4
	for ; len(raw) >= 16; raw = raw[16:] {
		addr := net.IP(append([]byte(nil), raw[0:4]...))
		if addr.Equal(net.IPv4zero.To4()) {
			continue
		}
		cand := macIPv4{
			addr: addr,
			mask: net.IP(append([]byte(nil), raw[4:8]...)),
		}
		if gw := net.IP(append([]byte(nil), raw[8:12]...)); !gw.Equal(net.IPv4zero.To4()) {
			cand.router = gw
		}
		if binary.BigEndian.Uint32(raw[12:16])&1 == 0 {
			partial = append(partial, cand)
			continue
		}
		candidates = append(candidates, cand)
	}
	if len(candidates) == 0 && len(partial) > 0 && ipv4Source != nil {
		if src := ipv4Source(); src != nil {
			for _, cand := range partial {
				if cand.addr.Equal(src) {
					candidates = append(candidates, cand)
					break
				}
			}
		}
	}
	if len(candidates) == 0 {
		return nil, nil
	}
	chosen := candidates[0]
	if len(candidates) > 1 && ipv4Source != nil {
		if src := ipv4Source(); src != nil {
			for _, cand := range candidates {
				if cand.addr.Equal(src) {
					chosen = cand
					break
				}
			}
		}
	}
	dns, err := os.ReadFile(filepath.Join(home, "network-dns"))
	if err != nil && !os.IsNotExist(err) {
		return nil, err
	}
	if err == nil {
		for _, line := range strings.Fields(string(dns)) {
			if strings.Contains(line, ":") {
				continue
			}
			if ip := net.ParseIP(line); ip != nil {
				if ip4 := ip.To4(); ip4 != nil {
					chosen.dns = append(chosen.dns, ip4.String())
				}
			}
		}
	}
	return &chosen, nil
}

func syncMacEthernet(root string) error {
	return syncMacEthernetWithSource(root, defaultMacIPv4Source)
}

func syncMacEthernetWithSource(root string, ipv4Source func() net.IP) error {
	path := filepath.Join(root, macSCPrefsRelPath)
	raw, err := os.ReadFile(path)
	if err != nil {
		if os.IsNotExist(err) {
			return nil
		}
		return err
	}
	v, err := readMacIPv4(filepath.Dir(root), ipv4Source)
	if err != nil || v == nil {
		return err
	}
	doc := map[string]any{}
	format, err := plist.Unmarshal(raw, &doc)
	if err != nil {
		return fmt.Errorf("read %s: %w", macSCPrefsRelPath, err)
	}
	changed := false
	services, _ := doc["NetworkServices"].(map[string]any)
	for _, s := range services {
		svc, _ := s.(map[string]any)
		iface, _ := svc["Interface"].(map[string]any)
		if svc == nil || iface["DeviceName"] != "en0" {
			continue
		}
		ipv4, _ := svc["IPv4"].(map[string]any)
		method, _ := ipv4["ConfigMethod"].(string)
		managed := method == "Manual" && ipv4[macAutoIPv4Key] == true
		if method != "DHCP" && !managed {
			continue
		}
		router := v.router
		if router == nil {
			router = v.addr
		}
		want := map[string]any{
			"ConfigMethod": "Manual",
			"Addresses":    []any{v.addr.String()},
			"SubnetMasks":  []any{v.mask.String()},
			"Router":       router.String(),
			macAutoIPv4Key: true,
		}
		if !reflect.DeepEqual(ipv4, want) {
			svc["IPv4"] = want
			changed = true
		}
		if syncMacDNS(svc, v.dns) {
			changed = true
		}
	}
	if !changed {
		return nil
	}
	out, err := plist.Marshal(doc, format)
	if err != nil {
		return fmt.Errorf("marshal %s: %w", macSCPrefsRelPath, err)
	}
	st, err := os.Stat(path)
	if err != nil {
		return err
	}
	return writeFileAtomicMode(path, out, st.Mode().Perm())
}

func syncMacDNS(svc map[string]any, wantDNS []string) bool {
	dns, _ := svc["DNS"].(map[string]any)
	rawCur, hasCurKey := dns["ServerAddresses"]
	curServers, curIsSlice := rawCur.([]any)
	autoServers, hasAuto := dns[macAutoDNSKey].([]any)
	_, hasAutoKey := dns[macAutoDNSKey]

	unconfigured := !hasCurKey || (curIsSlice && len(curServers) == 0)
	owned := hasAuto && curIsSlice && reflect.DeepEqual(curServers, autoServers)

	if !unconfigured && !owned {
		if hasAutoKey {
			delete(dns, macAutoDNSKey)
			return true
		}
		return false
	}

	if len(wantDNS) == 0 {
		if dns == nil {
			return false
		}
		changed := false
		if owned {
			delete(dns, "ServerAddresses")
			changed = true
		}
		if hasAutoKey {
			delete(dns, macAutoDNSKey)
			changed = true
		}
		return changed
	}

	if dns == nil {
		dns = map[string]any{}
		svc["DNS"] = dns
	}
	servers := make([]any, len(wantDNS))
	marker := make([]any, len(wantDNS))
	for i, d := range wantDNS {
		servers[i] = d
		marker[i] = d
	}
	if reflect.DeepEqual(dns["ServerAddresses"], servers) && reflect.DeepEqual(dns[macAutoDNSKey], marker) {
		return false
	}
	dns["ServerAddresses"] = servers
	dns[macAutoDNSKey] = marker
	return true
}
