// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"encoding/binary"
	"errors"
	"flag"
	"fmt"
	"hash/fnv"
	"os"
	"path/filepath"
	"strconv"
	"strings"

	"github.com/blacktop/lzfse-cgo"
	"golang.org/x/sys/unix"
)

type kv struct {
	k string
	v value
}

type value interface{}

type (
	vStr   string
	vData  []byte
	vNum   uint64
	vU32   uint64
	vBool  bool
	vArray []value
	vDict  []kv
)

func (d vDict) get(k string) (value, int) {
	for i, e := range d {
		if e.k == k {
			return e.v, i
		}
	}
	return nil, -1
}

func (d *vDict) set(k string, v value) {
	if _, i := d.get(k); i >= 0 {
		(*d)[i].v = v
		return
	}
	*d = append(*d, kv{k, v})
}

func (d *vDict) del(k string) {
	if _, i := d.get(k); i >= 0 {
		*d = append((*d)[:i], (*d)[i+1:]...)
	}
}

type dtProp struct {
	name        string
	value       []byte
	placeholder bool
}

type dtNode struct {
	props    []dtProp
	children []*dtNode
}

func (n *dtNode) prop(name string) ([]byte, bool) {
	for _, p := range n.props {
		if p.name == name {
			return p.value, true
		}
	}
	return nil, false
}

func parseDT(b []byte) (*dtNode, error) {
	var node func(off int) (*dtNode, int, error)
	node = func(off int) (*dtNode, int, error) {
		if off+8 > len(b) {
			return nil, 0, fmt.Errorf("short device tree")
		}
		nprops, nchildren := int(le.Uint32(b[off:])), int(le.Uint32(b[off+4:]))
		off += 8
		n := &dtNode{}
		for i := 0; i < nprops; i++ {
			if off+36 > len(b) {
				return nil, 0, fmt.Errorf("short device tree")
			}
			name := string(bytes.SplitN(b[off:off+32], []byte{0}, 2)[0])
			length := le.Uint32(b[off+32:])
			placeholder := length&0x80000000 != 0
			length &= 0x7FFFFFFF
			padded := (length + 3) &^ 3
			if off+36+int(padded) > len(b) {
				return nil, 0, fmt.Errorf("short device tree")
			}
			n.props = append(n.props, dtProp{name, b[off+36 : off+36+int(length)], placeholder})
			off += 36 + int(padded)
		}
		for i := 0; i < nchildren; i++ {
			c, next, err := node(off)
			if err != nil {
				return nil, 0, err
			}
			n.children = append(n.children, c)
			off = next
		}
		return n, off, nil
	}
	n, _, err := node(0)
	return n, err
}

func im4pPayload(b []byte) ([]byte, error) {
	header := func(p, limit int) (tag byte, start, end int, err error) {
		if p < 0 || p > limit || limit-p < 2 {
			return 0, 0, 0, fmt.Errorf("short IM4P")
		}
		tag = b[p]
		l := int(b[p+1])
		start = p + 2
		if l&0x80 != 0 {
			n := l & 0x7F
			if n == 0 || n > 4 || n > limit-start {
				return 0, 0, 0, fmt.Errorf("bad IM4P length")
			}
			l = 0
			for i := 0; i < n; i++ {
				l = l<<8 | int(b[start+i])
			}
			start += n
		}
		if l < 0 || l > limit-start {
			return 0, 0, 0, fmt.Errorf("short IM4P")
		}
		return tag, start, start + l, nil
	}
	tag, p, end, err := header(0, len(b))
	if err != nil || tag != 0x30 {
		return nil, fmt.Errorf("not an IM4P")
	}
	var fields [][]byte
	var tags []byte
	for p < end {
		t, s, e, err := header(p, end)
		if err != nil {
			return nil, err
		}
		fields, tags = append(fields, b[s:e]), append(tags, t)
		p = e
	}
	if len(fields) < 4 || string(fields[0]) != "IM4P" || tags[3] != 0x04 {
		return nil, fmt.Errorf("not an IM4P")
	}
	payload := fields[3]
	if bytes.HasPrefix(payload, []byte("bvx")) {
		out := lzfse.DecodeBuffer(payload)
		if len(out) == 0 {
			return nil, fmt.Errorf("cannot decompress the IM4P payload")
		}
		return out, nil
	}
	return payload, nil
}

type regNode struct {
	name, class string
	chain       []string
	planes      uint64
	props       vDict
	id          uint64
	children    []*regNode
}

var fills = map[string][]byte{
	"serial-number":           []byte("F2LXJ0NN0D27\x00"),
	"mlb-serial-number":       []byte("C07D27000000000AB\x00"),
	"region-info":             []byte("CH/A\x00"),
	"model-number":            []byte("MPUX3\x00"),
	"regulatory-model-number": []byte("A2649\x00"),
	"config-number":           make([]byte, 16),
	"unique-chip-id":          u64(0x001A2B3C4D5E6F70),
	"chip-id":                 u32(0x8110),
	"board-id":                u32(0x0E),
	"mac-address-wifi0":       {0x02, 0xd2, 0x7a, 0x00, 0x00, 0x01},
	"mac-address-bluetooth0":  {0x02, 0xd2, 0x7a, 0x00, 0x00, 0x02},
	"mac-address-ethernet0":   {0x02, 0xd2, 0x7a, 0x00, 0x00, 0x03},
	"local-mac-address":       {0x02, 0xd2, 0x7a, 0x00, 0x00, 0x01},
}

var added = map[string][]kv{
	"sep": {{"sepfw-loaded", vData(u32(1))}},
	"chosen": {
		{"display-scale", vData(u32(3))},
	},
}

var phoneAdded = map[string][]kv{
	"chosen": {
		{"certificate-production-status", vData(u32(1))},
		{"certificate-security-mode", vData(u32(1))},
		{"effective-production-status-ap", vData(u32(0))},
		{"effective-production-status-sep", vData(u32(1))},
		{"effective-security-mode-ap", vData(u32(1))},
		{"effective-security-mode-sep", vData(u32(1))},
	},
}

var watchFills = map[string][]byte{
	"chip-id":                 u32(0x8310),
	"board-id":                u32(0x08),
	"regulatory-model-number": []byte("A2978\x00"),
}
var watchAdded = map[string][]kv{
	"chosen": {{"display-scale", vData(u32(2))}},
}

var padFills = map[string][]byte{
	"serial-number":           []byte("F2LXJ0NN0J31\x00"),
	"mlb-serial-number":       []byte("C07J31000000000AB\x00"),
	"region-info":             []byte("LL/A\x00"),
	"model-number":            []byte("MK7M3\x00"),
	"regulatory-model-number": []byte("A2567\x00"),
	"board-id":                u32(0x04),
}

func doubleScaleAdded() map[string][]kv {
	chosen := append([]kv{}, phoneAdded["chosen"]...)
	return map[string][]kv{"chosen": append(chosen, kv{"display-scale", vData(u32(2))})}
}

var tvFills = map[string][]byte{
	"serial-number":           []byte("F2LXJ0NNJ255\x00"),
	"mlb-serial-number":       []byte("C07J25500000000AB\x00"),
	"region-info":             []byte("LL/A\x00"),
	"model-number":            []byte("MN873\x00"),
	"regulatory-model-number": []byte("A2737\x00"),
	"chip-id":                 u32(0x8110),
	"board-id":                u32(0x02),
}

var homeViewFills = map[string][]byte{
	"serial-number":     []byte("H0MEV1EWJ490\x00"),
	"mlb-serial-number": []byte("C07J49000000000AB\x00"),
	"region-info":       []byte("LL/A\x00"),
	"chip-id":           u32(0x8140),
	"board-id":          u32(0x02),
}

var visionFills = map[string][]byte{
	"serial-number":           []byte("F2LXJ0NNN301\x00"),
	"mlb-serial-number":       []byte("C07N30100000000AB\x00"),
	"region-info":             []byte("LL/A\x00"),
	"model-number":            []byte("MQL83\x00"),
	"regulatory-model-number": []byte("A2117\x00"),
	"chip-id":                 u32(0x8112),
	"board-id":                u32(0x42),
}

var deviceFills map[string][]byte
var deviceAdded map[string][]kv

var removed = map[string]bool{"xART": true, "ane": true}

func u32(v uint32) []byte { return binary.LittleEndian.AppendUint32(nil, v) }
func u64(v uint64) []byte { return binary.LittleEndian.AppendUint64(nil, v) }

func cstr(b []byte) string { return string(bytes.SplitN(b, []byte{0}, 2)[0]) }

var base = []string{"IOService", "IORegistryEntry", "OSObject"}

func cat(a []string, b ...string) []string { return append(append([]string{}, b...), a...) }

type ids struct{ next uint64 }

func (i *ids) take() uint64 { i.next++; return i.next - 1 }

func isAllZero(b []byte) bool {
	for _, x := range b {
		if x != 0 {
			return false
		}
	}
	return true
}

func fillProp(name string, primary, fallback map[string][]byte) ([]byte, bool) {
	if f, ok := primary[name]; ok {
		return f, true
	}
	if f, ok := fallback[name]; ok {
		return f, true
	}
	return nil, false
}

func dtToNodes(n *dtNode, id *ids) *regNode {
	var props vDict
	for _, p := range n.props {
		if p.placeholder {
			if f, ok := fillProp(p.name, deviceFills, fills); ok {
				props.set(p.name, vData(f))
			}
			continue
		}
		if len(p.value) > 0 && isAllZero(p.value) {
			if f, ok := fillProp(p.name, deviceFills, fills); ok {
				props.set(p.name, vData(f))
				continue
			}
		}
		props.set(p.name, vData(p.value))
	}
	name := "device-tree"
	if v, ok := n.prop("name"); ok && cstr(v) != "" {
		name = cstr(v)
	}
	for _, e := range added[name] {
		props.set(e.k, e.v)
	}
	for _, e := range deviceAdded[name] {
		props.set(e.k, e.v)
	}
	r := &regNode{name: name, class: "IOService", chain: []string{"IOService", "IORegistryEntry", "OSObject"},
		planes: 2, props: props, id: id.take()}
	for _, c := range n.children {
		v, _ := c.prop("name")
		if removed[cstr(v)] {
			continue
		}
		r.children = append(r.children, dtToNodes(c, id))
	}
	return r
}

func service(name, cls string, chain []string, props vDict, id *ids) *regNode {
	p := vDict{{"IOClass", vStr(cls)}, {"IOProviderClass", vStr("IOResources")},
		{"IOMatchCategory", vStr(cls)}, {"IOUserClientClass", vStr(cls + "UserClient")}}
	for _, e := range props {
		p.set(e.k, e.v)
	}
	return &regNode{name: name, class: cls, chain: cat(chain, cls), planes: 1, props: p, id: id.take()}
}

func strs(s ...string) vArray {
	var a vArray
	for _, x := range s {
		a = append(a, vStr(x))
	}
	return a
}

func volumeUUID(bsd string) string {
	h := fnv.New32a()
	h.Write([]byte(bsd))
	return fmt.Sprintf("D27A%08X-0000-4000-8000-000000000001", h.Sum32()%0xFFFFFFFF)
}

func scalerService(id *ids, hdr bool) *regNode {
	caps := vDict{
		{"IOSurfaceAcceleratorFilterHorizontalTapsCount", vNum(2)},
		{"IOSurfaceAcceleratorFilterVerticalTapsCount", vNum(2)},
		{"IOSurfaceAcceleratorFilterHorizontalPhasesCount", vNum(256)},
		{"IOSurfaceAcceleratorFilterVerticalPhasesCount", vNum(256)},
		{"IOSurfaceAcceleratorFilterCoefficientsPrePointBits", vNum(2)},
		{"IOSurfaceAcceleratorFilterCoefficientsPostPointBits", vNum(8)},
		{"IOSurfaceAcceleratorCapabilitiesSymmetricScaling", vBool(false)},
		{"IOSurfaceAcceleratorCapabilitiesMaxHUpscale", vNum(4)},
		{"IOSurfaceAcceleratorCapabilitiesMaxVUpscale", vNum(4)},
		{"IOSurfaceAcceleratorCapabilitiesMaxHDownscale", vNum(4)},
		{"IOSurfaceAcceleratorCapabilitiesMaxVDownscale", vNum(4)},
		{"IOSurfaceAcceleratorCapabilitiesMinSourceWidth", vNum(2)},
		{"IOSurfaceAcceleratorCapabilitiesMinSourceHeight", vNum(2)},
		{"IOSurfaceAcceleratorCapabilitiesMinDestWidth", vNum(2)},
		{"IOSurfaceAcceleratorCapabilitiesMinDestHeight", vNum(2)},
	}
	if hdr {
		caps = append(caps, kv{"IOSurfaceAcceleratorCapabilitiesHDR", vBool(true)})
	}
	return service("iDroidPreviewScaler", "AppleM2ScalerCSCDriver", base, vDict{
		{"IOSurfaceAcceleratorCapabilitiesDict", caps},
	}, id)
}

func cameraServices(id *ids) []*regNode {
	return []*regNode{
		scalerService(id, false),
		service("iDroidCamera", "AppleCamera", base, vDict{{"FirmwareLoaded", vBool(true)}}, id),
	}
}

func buildRegistry(dt *dtNode, camera bool) *regNode {
	return buildRegistryWithIdentity(dt, camera, nil)
}

func buildRegistryWithIdentity(dt *dtNode, camera bool, devID *deviceIdentity) *regNode {
	id := &ids{0x100000100}
	deviceFills, deviceAdded = nil, phoneAdded
	m, _ := dt.prop("model")
	watch := strings.HasPrefix(cstr(m), "Watch")
	if watch {
		deviceFills, deviceAdded = watchFills, watchAdded
	}
	pad := strings.HasPrefix(cstr(m), "iPad")
	if pad {
		deviceFills, deviceAdded = padFills, doubleScaleAdded()
	}
	homeView := cstr(m) == "HomeAccessory17,1"
	if homeView {
		deviceFills, deviceAdded = homeViewFills, doubleScaleAdded()
	}
	tv := cstr(m) == "AppleTV14,1"
	if tv {
		deviceFills, deviceAdded = tvFills, doubleScaleAdded()
	}
	vision := cstr(m) == visionDevice
	if vision {
		deviceFills = visionFills
		deviceAdded = map[string][]kv{
			"chosen": {
				{"display-scale", vData(u32(2))},
				{"board-id", vData(visionFills["board-id"])},
				{"chip-id", vData(visionFills["chip-id"])},
			},
		}
	}
	if devID != nil {
		deviceFills = applyIdentityFills(deviceFills, devID)
	}
	tree := dtToNodes(dt, id)
	services := []*regNode{
		service("IOResources", "IOResources", base, vDict{{"IOKit", vBool(true)}, {"IOBSD", vBool(true)},
			{"IOConsoleUsers", vBool(true)}}, id),
		service("AppleMobileFileIntegrity", "AppleMobileFileIntegrity", base, nil, id),
		service("IOPMrootDomain", "IOPMrootDomain", base,
			vDict{{"SleepSupported", vBool(false)}, {"System Capabilities", vNum(0x1f)}}, id),
		service("IOCoreSurfaceRoot", "IOSurfaceRoot", base, nil, id),
		service("AppleSEPManager", "AppleSEPManager", base, nil, id),
		service("AppleKeyStore", "AppleKeyStore", base, nil, id),
	}
	if camera {
		services = append(services, cameraServices(id)...)
	} else if tv {
		services = append(services, scalerService(id, true))
	}
	services = append(services,
		service("IOKitDiagnostics", "IOKitDiagnostics", base, nil, id),
		service("IOUserServer", "IOUserServer", base, nil, id),
	)
	media := []string{"IOMedia", "IOStorage", "IOService", "IORegistryEntry", "OSObject"}
	const apfsContent = "41504653-0000-11AA-AA11-00306543ECAC"
	roleValues := map[string]uint64{"System": 0x1, "User": 0x2, "Recovery": 0x4, "VM": 0x8, "Preboot": 0x10,
		"Installer": 0x20, "Data": 0x40, "Baseband": 0x80, "Update": 0xC0, "xART": 0x100, "Hardware": 0x140}
	volume := func(bsd, role, name string, writable, sealed bool, snapshot string) *regNode {
		parts := strings.Split(bsd, "s")
		minor, _ := strconv.Atoi(parts[len(parts)-1])
		sealedStr := "No"
		if sealed {
			sealedStr = "Yes"
		}
		props := vDict{{"BSD Name", vStr(bsd)}, {"RoleValue", vNum(roleValues[role])}, {"BSD Major", vNum(1)},
			{"BSD Minor", vNum(uint64(minor + 3))}, {"Role", strs(role)}, {"FullName", vStr(name)},
			{"UUID", vStr(volumeUUID(bsd))}, {"Content", vStr(apfsContent)}, {"Writable", vBool(writable)},
			{"Sealed", vStr(sealedStr)}, {"Whole", vBool(false)}, {"Leaf", vBool(true)}, {"Removable", vBool(false)},
			{"Ejectable", vBool(false)}, {"Encrypted", vBool(!sealed)}, {"Size", vNum(4 << 30)},
			{"Preferred Block Size", vNum(4096)}, {"Open", vBool(true)}, {"Status", vStr("Online")}}
		var kids []*regNode
		if snapshot != "" {
			kids = append(kids, &regNode{name: snapshot, class: "AppleAPFSSnapshot", chain: cat(media, "AppleAPFSSnapshot"),
				planes: 1, id: id.take(), props: vDict{{"BSD Name", vStr(bsd + "s1")}, {"Role", strs(role)},
					{"Content", vStr(apfsContent)}, {"Writable", vBool(false)}}})
		}
		return &regNode{name: name, class: "AppleAPFSVolume", chain: cat(media, "AppleAPFSVolume"), planes: 1,
			id: id.take(), props: props, children: kids}
	}
	container := &regNode{name: "AppleAPFSContainer", class: "AppleAPFSContainer",
		chain:  []string{"AppleAPFSContainer", "IOStorage", "IOService", "IORegistryEntry", "OSObject"},
		planes: 1, id: id.take(),
		props: vDict{{"BSD Name", vStr("disk0s1")}, {"Content", vStr("EF57347C-0000-11AA-AA11-00306543ECAC")},
			{"UUID", vStr("D27A0000-0000-4000-8000-0000000000C0")}}}
	container.children = []*regNode{
		volume("disk0s1s1", "System", "System", false, true, "com.apple.os.update-0000000000000000"),
		volume("disk0s1s2", "Data", "Data", true, false, ""),
		volume("disk0s1s3", "Preboot", "Preboot", true, false, ""),
		volume("disk0s1s4", "VM", "VM", true, false, ""),
		volume("disk0s1s5", "Update", "Update", true, false, ""),
		volume("disk0s1s6", "xART", "xART", true, false, ""),
		volume("disk0s1s7", "Hardware", "Hardware", true, false, ""),
	}
	if homeView {
		container.chain = cat(container.chain[1:], "AppleAPFSContainer", "AppleAPFSContainerScheme", "IOPartitionScheme")
		container.children = append(container.children, volume("disk0s1s8", "User", "Guest", true, false, ""))
	}
	physical := &regNode{name: "APPLE SSD", class: "IOMedia", chain: media, planes: 1, id: id.take(),
		props: vDict{{"BSD Name", vStr("disk0")}, {"Whole", vBool(true)}, {"Size", vNum(128 << 30)},
			{"BSD Major", vNum(1)}, {"BSD Minor", vNum(0)}, {"Preferred Block Size", vNum(4096)},
			{"Content", vStr("GUID_partition_scheme")}}}
	physical.children = []*regNode{{name: "Container", class: "IOMedia", chain: media, planes: 1, id: id.take(),
		props: vDict{{"BSD Name", vStr("disk0s1")}, {"Content", vStr(strings.Replace(apfsContent, "41504653", "7C3457EF", 1))},
			{"BSD Major", vNum(1)}, {"BSD Minor", vNum(1)}, {"Preferred Block Size", vNum(4096)},
			{"Whole", vBool(false)}, {"Size", vNum(128 << 30)}},
		children: []*regNode{container}}}
	if homeView {
		physical.children[0].chain = cat(media, "AppleAPFSMedia")
	}
	blkDev := &regNode{name: "IOBlockStorageDevice", class: "IOBlockStorageDevice",
		chain:  []string{"IOBlockStorageDevice", "IOService", "IORegistryEntry", "OSObject"},
		planes: 1, id: id.take(), children: []*regNode{physical}}
	services = append(services, blkDev)

	if tv {
		services = append(services,
			hidService(id, "keyboard", "Keyboard", 0x01, 0x06,
				vDict{{"Built-In", vBool(true)}, {"Transport", vStr("USB")}}),
			hidService(id, "touchpad", "Siri Remote", 0x0D, 0x05, vDict{
				{"Built-In", vBool(false)},
				{"DisplayIntegrated", vBool(false)},
				{"Transport", vStr("BluetoothLowEnergy")},
				{"VendorID", vNum(0x004C)},
				{"ProductID", vNum(0x0314)},
				{"PhysicalDeviceUniqueID", vStr("IDROID-SIRI-REMOTE-001")},
				{"Sensor Surface Width", vNum(3300)},
				{"Sensor Surface Height", vNum(3300)},
				{"SurfaceDimensions", vDict{{"Width", vNum(3300)}, {"Height", vNum(3300)}}},
			}),
			hidService(id, "buttons", "Siri Remote", 0x0C, 0x01, vDict{
				{"Built-In", vBool(false)},
				{"Transport", vStr("BluetoothLowEnergy")},
				{"VendorID", vNum(0x004C)},
				{"ProductID", vNum(0x0314)},
				{"PhysicalDeviceUniqueID", vStr("IDROID-SIRI-REMOTE-001")},
			}))
	} else {
		services = append(services,
			hidService(id, "touchscreen", "Touchscreen", 0x0D, 0x04, vDict{{"DisplayIntegrated", vBool(true)}}),
			hidService(id, "buttons", "Buttons", 0x0C, 0x01, nil))
	}
	if watch {
		services = append(services, accelerometerService(id))
	} else if vision {
		services = append(services,
			keyboardService(id),
			hidService(id, "pointer", "Magic Trackpad", 0x01, 0x02, vDict{
				{"Built-In", vBool(false)}, {"Transport", vStr("Bluetooth")},
				{"VendorID", vNum(0x004c)}, {"ProductID", vNum(0x0265)},
			}))
	} else if !tv && !homeView {
		services = append(services, stylusService(id))
		services = append(services, motionServices(id)...)
		services = append(services, ringerService(id), keyboardService(id), gamepadService(id), mouseService(id), lightService(id))
	}

	services = append(services, batteryService(id))

	var find func(n *regNode, name string) *regNode
	find = func(n *regNode, name string) *regNode {
		if n.name == name {
			return n
		}
		for _, c := range n.children {
			if r := find(c, name); r != nil {
				return r
			}
		}
		return nil
	}
	if fs := find(tree, "filesystems"); fs != nil {
		fs.props.del("e-apfs")
	}
	var drop func(n *regNode, name string)
	drop = func(n *regNode, name string) {
		kept := n.children[:0]
		for _, c := range n.children {
			if c.name != name {
				kept = append(kept, c)
			}
		}
		n.children = kept
		for _, c := range n.children {
			drop(c, name)
		}
	}
	drop(tree, "wlan")
	drop(tree, "baseband")
	if tv || pad {
		drop(tree, "dispext0")
	}
	disp0 := find(tree, "disp0")
	if disp0 == nil && (tv || vision) {
		if armIO := find(tree, "arm-io"); armIO != nil {
			compatible := "disp0,t8110"
			if vision {
				compatible = "disp0,t8112"
			}
			disp0 = &regNode{
				name:   "disp0",
				class:  "IOService",
				chain:  []string{"IOService", "IORegistryEntry", "OSObject"},
				planes: 2,
				id:     id.take(),
				props: vDict{
					{"name", vData([]byte("disp0\x00"))},
					{"device_type", vData([]byte("display-subsystem\x00"))},
					{"compatible", vData([]byte(compatible + "\x00"))},
					{"primary", vData(u32(0))},
					{"dot-pitch-float", vData(u32(0x43100000))},
				},
			}
			if vision {
				disp0.planes = 3
				disp0.props.set("dot-pitch-float", vData(u32(0x43840000)))
			}
			armIO.children = append(armIO.children, disp0)
		}
	}
	if disp0 != nil {
		fb := &regNode{name: "disp0", class: "IOMobileFramebufferShim",
			chain: append([]string{"IOMobileFramebufferShim", "IOMobileFramebuffer"}, base...), planes: 1, id: id.take(),
			props: vDict{{"IOClass", vStr("IOMobileFramebufferShim")}, {"IOProviderClass", vStr("AppleARMIODevice")},
				{"IOUserClientClass", vStr("IOMobileFramebufferUserClient")}, {"IOMFBDisplayExternal", vBool(false)},
				{"IOMFBNumLayers", framebufferLayers()}}}
		if tv {
			tvDisplay(fb, panels[cstr(m)])
			avNode := func(cls, uiKey string, extra ...kv) *regNode {
				props := vDict{
					{"IOClass", vStr(cls)},
					{"Location", vStr("External")},
					{"Transport", vStr("HDMI")},
					{uiKey, vBool(true)},
				}
				props = append(props, extra...)
				return &regNode{
					name: cls, class: cls,
					chain:  append([]string{cls}, base...),
					planes: 1, id: id.take(),
					props: props,
				}
			}
			services = append(services,
				avNode("IOAVController", "IOAVControllerUserInterfaceSupported"),
				avNode("IOAVService", "IOAVServiceUserInterfaceSupported",
					kv{"Physical Address", vData([]byte{0x10, 0x00})}),
				avNode("IOAVVideoInterface", "IOAVVideoInterfaceUserInterfaceSupported",
					kv{"AudioLatencyProgressiveMS", vU32(0)},
					kv{"AudioLatencyInterlacedMS", vU32(0)},
					kv{"VideoLatencyProgressiveMS", vU32(0)},
					kv{"VideoLatencyInterlacedMS", vU32(0)}),
			)
		}
		disp0.children = append(disp0.children, fb)
		if vision {
			disp0.children = append(disp0.children, &regNode{
				name: "disp0-service", class: "AFKEndpointInterface",
				chain:  append([]string{"AFKEndpointInterface"}, base...),
				planes: 1, id: id.take(),
				props: vDict{{"IOClass", vStr("AFKEndpointInterface")}, {"role", vStr("bora-dcps")}},
			})
		}
	}
	if node := find(tree, "backlight"); node != nil {
		clampBacklightEDRHeadroom(&node.props)
		if lcd(dt) || strings.HasPrefix(cstr(m), "iPhone") && backlightTable(dt) {
			node.children = append(node.children, backlightService(node, id))
		}
	}
	model, compatible, board := []byte("iPhone14,7\x00"), []byte("D27AP\x00iPhone14,7\x00AppleARM\x00"), "D27AP"
	if m, ok := dt.prop("model"); ok && len(m) > 1 {
		model = m
	}
	if c, ok := dt.prop("compatible"); ok && len(c) > 1 {
		compatible, board = c, cstr(c)
	}
	platformSerial := cstr(fills["serial-number"])
	if s, ok := deviceFills["serial-number"]; ok {
		platformSerial = cstr(s)
	}
	platformUUID := "6B0E3C9A-1D27-4F2A-9C11-D27A00000001"
	if devID != nil {
		platformSerial = devID.Serial
		platformUUID = devID.UUID
	}
	platform := &regNode{name: board, class: "AppleARMPE",
		chain: []string{"AppleARMPE", "IOPlatformExpert", "IOService", "IORegistryEntry", "OSObject"}, planes: 1, id: id.take(),
		props: vDict{{"IOPlatformSerialNumber", vStr(platformSerial)},
			{"IOPlatformUUID", vStr(platformUUID)},
			{"model", vData(model)}, {"compatible", vData(compatible)},
			{"IOPolledInterface", vStr("")}},
		children: services}
	return &regNode{name: "Root", class: "IORegistryEntry", chain: []string{"IORegistryEntry", "OSObject"}, planes: 3,
		id: 0x100000100 - 1, props: vDict{{"IOKitBuildVersion", vStr("Darwin Kernel Version 27.2.0")},
			{"OSKernelCPUType", vU32(0x0100000C)}, {"OSKernelCPUSubtype", vU32(2)},
			{"IORegistryPlanes", vDict{{"IOService", vStr("IOService")}, {"IODeviceTree", vStr("IODeviceTree")}}}},
		children: []*regNode{platform, tree}}
}

func framebufferLayers() value {
	return vDict{{"MaxNumLayers", vU32(1)}, {"FullFrameRequired", vBool(true)}}
}

func tvDisplay(fb *regNode, panel [3]int) {
	w, h := uint32(panel[0]), uint32(panel[1])
	fb.props.set("IOFBTransform", vU32(0))
	fb.props.set("IOMFBUUID", vStr("69447269-6F69-4400-8000-000000000000"))
	fb.props.set("IOMFBDisplayRefresh", vU32(60))
	fb.props.set("AppleTV", vBool(true))
	fb.props.set("IOMFBDisplayExternal", vBool(true))
	fb.props.set("Transport", vDict{{"Downstream", vStr("HDMI")}, {"Upstream", vStr("HDMI")}})
	fb.props.set("DisplayAttributes", vDict{
		{"ProductAttributes", vDict{
			{"ManufacturerID", vStr("APP")},
			{"LegacyManufacturerID", vU32(0x0610)},
			{"ProductID", vU32(0xA050)},
			{"ProductName", vStr("Virtual Display")},
			{"SerialNumber", vU32(1)},
			{"YearOfManufacture", vU32(2026)},
			{"WeekOfManufacture", vU32(1)},
			{"MaxHorizontalImageSize", vU32(160)},
			{"MaxVerticalImageSize", vU32(90)},
		}},
		{"DefaultColorSpaceIsSRGB", vBool(false)},
		{"NativeFormatHorizontalPixels", vU32(w)},
		{"NativeFormatVerticalPixels", vU32(h)},
		{"SupportsPQEOTF", vBool(true)},
		{"SupportsBT2020YCC", vBool(true)},
		{"SupportsHDRStaticMetadataType1", vBool(true)},
		{"SupportsDiscreteMediaRefreshRate", vBool(false)},
		{"Luminance", vDict{
			{"Min", vU32(66)},
			{"Max", vU32(1000 << 16)},
			{"MaxFrameAverage", vU32(600 << 16)},
		}},
	})
	makeColor := func(id, enc, depth, colorimetry, eotf, dr, score uint32) vDict {
		return vDict{
			{"ID", vU32(id)}, {"PixelEncoding", vU32(enc)}, {"Depth", vU32(depth)},
			{"Colorimetry", vU32(colorimetry)}, {"EOTF", vU32(eotf)},
			{"DynamicRange", vU32(dr)}, {"Score", vU32(score)},
		}
	}
	colors := vArray{
		makeColor(1, 0, 8, 1, 0, 0, 100),
		makeColor(2, 3, 8, 1, 0, 1, 90),
		makeColor(3, 2, 8, 1, 0, 1, 80),
		makeColor(4, 0, 10, 7, 2, 0, 100),
		makeColor(5, 3, 10, 7, 2, 1, 90),
		makeColor(6, 2, 10, 7, 2, 1, 80),
		makeColor(7, 1, 10, 7, 2, 1, 70),
	}
	fb.props.set("ColorElements", colors)
	timing := vDict{
		{"ID", vU32(1)}, {"IsPreferred", vBool(true)}, {"IsVirtual", vBool(false)},
		{"IsOverscanned", vBool(false)}, {"Score", vU32(100)},
		{"HorizontalAttributes", vDict{
			{"Active", vU32(w)}, {"Total", vU32(w + 80)},
			{"PreciseSyncRate", vU32(60 << 16)}, {"SyncRate", vU32(60 << 16)},
		}},
		{"VerticalAttributes", vDict{
			{"Active", vU32(h)}, {"Total", vU32(h + 60)},
			{"PreciseSyncRate", vU32(60 << 16)}, {"SyncRate", vU32(60 << 16)},
		}},
		{"ColorModes", colors},
		{"DiscreteMediaRefreshRates", vArray{}},
	}
	fb.props.set("TimingElements", vArray{timing})
	fb.props.set("PreferredTimingElements", vArray{timing})
}

func lcd(dt *dtNode) bool {
	for _, c := range dt.children {
		if n, _ := c.prop("name"); cstr(n) == "backlight" {
			_, ok := c.prop("milliAmps2DACTablePart1")
			return ok
		}
	}
	return false
}

func clampBacklightEDRHeadroom(props *vDict) {
	const oneFixed = 1 << 16
	for _, key := range []string{"EDRPotentialHeadroom", "EDRReferenceHeadroom"} {
		v, _ := props.get(key)
		d, ok := v.(vData)
		if !ok || len(d) != 4 {
			continue
		}
		if binary.LittleEndian.Uint32(d) > oneFixed {
			props.set(key, vData(u32(oneFixed)))
		}
	}
}

func backlightTable(dt *dtNode) bool {
	for _, c := range dt.children {
		if n, _ := c.prop("name"); cstr(n) == "backlight" {
			_, ok := c.prop("backlight-marketing-table")
			return ok
		}
	}
	return false
}

func backlightService(node *regNode, id *ids) *regNode {
	fixed := func(name string) uint64 {
		if v, _ := node.props.get(name); v != nil {
			if d, ok := v.(vData); ok && len(d) == 4 {
				return uint64(binary.LittleEndian.Uint32(d))
			}
		}
		return 0
	}
	most, mid, least := fixed("LmaxProduct"), fixed("LmidProduct"), fixed("LminProduct")
	level := func(min, max, v uint64) vDict {
		return vDict{{"min", vNum(min)}, {"max", vNum(max)}, {"value", vNum(v)}}
	}
	milli := func(f uint64) uint64 { return f * 1000 >> 16 }
	return service("AppleARMBacklight", "AppleARMBacklight", base, vDict{
		{"IOProviderClass", vStr("AppleARMIODevice")}, {"backlight-control", vBool(true)},
		{"IODisplayParameters", vDict{{"brightness", level(0, 0x10000, 0x8000)},
			{"BrightnessMilliNits", level(milli(least), milli(most), milli(mid))},
			{"BrightnessMicroAmps", level(0, milli(fixed("calibratedMaxCurrent")), milli(fixed("calibratedMidCurrent")))}}},
		{"backlight-calibration-parameters", vDict{{"lMaxProduct", vNum(most)}, {"lMidProduct", vNum(mid)},
			{"lMinProduct", vNum(least)}, {"lMaxPanel", vNum(most)}, {"lMidPanel", vNum(mid)},
			{"lMinPanel", vNum(least)}, {"milliAmps2NitsScaleFactor", vNum(1 << 16)},
			{"current-for-max-backlight", vNum(fixed("calibratedMaxCurrent"))},
			{"current-for-mid-backlight", vNum(fixed("calibratedMidCurrent"))},
			{"hardware-max-current-limit", vNum(fixed("calibratedMaxCurrent"))}}}}, id)
}

func batteryService(id *ids) *regNode {
	return service("AppleSmartBattery", "AppleSmartBattery", cat(base, "IOPMPowerSource"),
		vDict{{"IOUserClientClass", vStr("AppleSmartBatteryManagerUserClient")},
			{"BatteryInstalled", vBool(false)}, {"ExternalConnected", vBool(false)},
			{"AppleRawExternalConnected", vBool(false)}, {"ExternalChargeCapable", vBool(false)},
			{"IsCharging", vBool(false)}, {"FullyCharged", vBool(false)}, {"AtCriticalLevel", vBool(false)},
			{"CurrentCapacity", vNum(0)}, {"MaxCapacity", vNum(100)},
			{"AppleRawCurrentCapacity", vNum(0)}, {"AppleRawMaxCapacity", vNum(3279)},
			{"NominalChargeCapacity", vNum(3279)}, {"DesignCapacity", vNum(3279)},
			{"Voltage", vNum(0)}, {"Amperage", vNum(0)}, {"InstantAmperage", vNum(0)},
			{"Temperature", vNum(0)}, {"CycleCount", vNum(0)},
			{"BatteryData", vDict{{"DesignCapacity", vNum(3279)}, {"NominalChargeCapacity", vNum(3279)},
				{"FullAvailableCapacity", vNum(3279)}, {"AppleRawMaxCapacity", vNum(3279)},
				{"AppleRawCurrentCapacity", vNum(0)}, {"StateOfCharge", vNum(0)},
				{"Voltage", vNum(0)}, {"CycleCount", vNum(0)}}},
			{"Serial", vStr("IDROIDBATTERY001")}}, id)
}

const (
	sDict, sArray, sNumber, sSymbol, sString, sData, sBool = 0x01000000, 0x02000000, 0x04000000, 0x08000000, 0x09000000, 0x0A000000, 0x0B000000
	sEnd                                                   = 0x80000000
)

type ser struct{ out []byte }

func (s *ser) word(w uint32) { s.out = le.AppendUint32(s.out, w) }
func hidService(id *ids, name, product string, page, usage uint64, extra vDict) *regNode {
	props := vDict{{"IOClass", vStr("IOHIDEventDriver")}, {"IOProviderClass", vStr("IOHIDInterface")},
		{"IOUserClientClass", vStr("IOHIDEventServiceUserClient")},
		{"HIDServiceSupport", vBool(true)}, {"Built-In", vBool(true)},
		{"Transport", vStr("SPI")}, {"Product", vStr(product)}, {"Manufacturer", vStr("Apple Inc.")},
		{"VendorID", vNum(0x05AC)}, {"ProductID", vNum(0)}, {"LocationID", vNum(0)},
		{"PrimaryUsagePage", vNum(page)}, {"PrimaryUsage", vNum(usage)},
		{"DeviceUsagePairs", vArray{vDict{{"DeviceUsagePage", vNum(page)}, {"DeviceUsage", vNum(usage)}}}},
		{"ReportInterval", vNum(8333)}}
	for _, e := range extra {
		props.set(e.k, e.v)
	}
	return &regNode{name: name, class: "IOHIDEventDriver", chain: cat(base, "IOHIDEventDriver", "IOHIDEventService"),
		planes: 1, id: id.take(), props: props}
}

func stylusService(id *ids) *regNode {
	return hidService(id, "stylus", "Apple Pencil", 0x0D, 0x20, vDict{
		{"DisplayIntegrated", vBool(true)},
		{"AccurateMaxDigitizerPressureValue", vNum(500)},
		{"DeviceUsagePairs", vArray{
			vDict{{"DeviceUsagePage", vNum(0x0D)}, {"DeviceUsage", vNum(0x20)}},
			vDict{{"DeviceUsagePage", vNum(0x0D)}, {"DeviceUsage", vNum(0x02)}},
		}},
	})
}

func accelerometerService(id *ids) *regNode {
	return hidService(id, "accel", "Accelerometer", 0xFF00, 0x03, nil)
}

func motionServices(id *ids) []*regNode {
	fastPath := vDict{
		{"IOCFPlugInTypes", vDict{{"0B842ADD-C395-4352-95F6-6585EB515623", vStr("IOHIDFamily.kext/PlugIns/IOHIDLib.plugin")}}}}
	return []*regNode{accelerometerService(id),
		hidService(id, "gyro", "Gyro", 0xFF00, 0x09, nil),
		hidService(id, "compass", "Compass", 0xFF00, 0x0A, nil),
		hidService(id, "compassmotion", "Compass Device Motion", 0xFF0C, 0x04, fastPath),
		hidService(id, "compassmotionaccessory", "Accessory Compass Device Motion", 0xFF0C, 0x08, fastPath),
		hidService(id, "devicemotion", "Device Motion", 0xFF0C, 0x05, fastPath),
		hidService(id, "orientation", "Device Orientation", 0x20, 0x8A, nil)}
}

func lightService(id *ids) *regNode {
	return hidService(id, "als", "ALS", 0xFF00, 0x04, vDict{{"ALSSensorType", vNum(9)}})
}

func ringerService(id *ids) *regNode {
	return hidService(id, "ringer", "Ringer", 0x0B, 0x01, nil)
}

func keyboardService(id *ids) *regNode {
	return hidService(id, "keyboard", "Keyboard", 0x01, 0x06, vDict{
		{"Built-In", vBool(false)}, {"Transport", vStr("USB")}, {"CountryCode", vNum(0)}, {"StandardType", vNum(0)},
		{"KeyboardEnabledByEvent", vBool(true)}, {"KeyboardEnabled", vBool(false)},
		{"KeyboardEnabledEvent", vDict{{"EventType", vNum(3)}, {"UsagePage", vNum(0x07)}, {"Usage", vNum(0x66)}}}})
}

func gamepadService(id *ids) *regNode {
	element := func(page, usage uint64) value {
		return vDict{{"UsagePage", vNum(page)}, {"Usage", vNum(usage)}}
	}
	elements := vArray{}
	for _, u := range []uint64{0x30, 0x31, 0x32, 0x35, 0x90, 0x91, 0x92, 0x93} {
		elements = append(elements, element(0x01, u))
	}
	for u := uint64(1); u <= 10; u++ {
		elements = append(elements, element(0x09, u))
	}
	keys := vArray{}
	for _, u := range []uint64{0x223, 0x204, 0x209, 0xb2} {
		keys = append(keys, element(0x0C, u))
	}
	return hidService(id, "gamepad", "Game Controller", 0x01, 0x05, vDict{
		{"Built-In", vBool(false)}, {"Transport", vStr("Bluetooth")}, {"Authenticated", vBool(true)},
		{"GameControllerSupport", vBool(true)}, {"GameControllerCategory", vStr("mfi")}, {"GameControllerType", vNum(1)},
		{"Keyboard", vDict{{"Elements", keys}}},
		{"GameControllerPointer", vDict{{"Elements", elements}}}})
}

func mouseService(id *ids) *regNode {
	element := func(page, usage uint64, relative bool) value {
		return vDict{{"UsagePage", vNum(page)}, {"Usage", vNum(usage)}, {"IsRelative", vBool(relative)}}
	}
	pointer := vArray{element(1, 0x30, true), element(1, 0x31, true)}
	for button := uint64(1); button <= 8; button++ {
		pointer = append(pointer, element(9, button, false))
	}
	scroll := vArray{element(1, 0x38, true), element(0x0C, 0x238, true)}
	return hidService(id, "mouse", "Mouse", 1, 2, vDict{
		{"Built-In", vBool(false)}, {"Transport", vStr("USB")},
		{"DeviceUsagePairs", vArray{
			vDict{{"DeviceUsagePage", vNum(1)}, {"DeviceUsage", vNum(2)}},
			vDict{{"DeviceUsagePage", vNum(1)}, {"DeviceUsage", vNum(1)}}}},
		{"RelativePointer", vDict{{"Elements", pointer}}}, {"Scroll", vDict{{"Elements", scroll}}},
		{"SupportedHIDEventMask", vNum(1<<17 | 1<<6)},
		{"HIDPointerButtonCount", vU32(8)},
		{"HIDPointerAccelerationType", vStr("HIDMouseAcceleration")},
		{"HIDScrollAccelerationType", vStr("HIDMouseScrollAcceleration")},
		{"HIDPointerResolution", vU32(400 << 16)}, {"HIDScrollResolution", vU32(9 << 16)}})
}

func (s *ser) bytes(b []byte) {
	s.out = append(s.out, b...)
	for len(s.out)%4 != 0 {
		s.out = append(s.out, 0)
	}
}

func (s *ser) value(v value, last bool) {
	e := uint32(0)
	if last {
		e = sEnd
	}
	switch x := v.(type) {
	case vStr:
		s.word(sString | e | uint32(len(x)))
		s.bytes([]byte(x))
	case vData:
		s.word(sData | e | uint32(len(x)))
		s.bytes(x)
	case vNum:
		s.word(sNumber | e | 64)
		s.out = le.AppendUint64(s.out, uint64(x))
	case vU32:
		s.word(sNumber | e | 32)
		s.out = le.AppendUint64(s.out, uint64(x))
	case vBool:
		b := uint32(0)
		if x {
			b = 1
		}
		s.word(sBool | e | b)
	case vDict:
		s.word(sDict | e | uint32(len(x)))
		for i, item := range x {
			kb := append([]byte(item.k), 0)
			s.word(sSymbol | uint32(len(kb)))
			s.bytes(kb)
			s.value(item.v, i == len(x)-1)
		}
	case vArray:
		s.word(sArray | e | uint32(len(x)))
		for i, item := range x {
			s.value(item, i == len(x)-1)
		}
	default:
		panic(fmt.Sprintf("registry: no serialization for %T", v))
	}
}

func nodeValue(n *regNode) value {
	var children vArray
	for _, c := range n.children {
		children = append(children, nodeValue(c))
	}
	if children == nil {
		children = vArray{}
	}
	return vDict{{"name", vStr(n.name)}, {"class", vStr(n.class)}, {"chain", strs(n.chain...)},
		{"id", vNum(n.id)}, {"planes", vNum(n.planes)}, {"props", n.props}, {"children", children}}
}

func serializeRegistry(root value) []byte {
	s := &ser{out: []byte{0xd3, 0, 0, 0}}
	s.value(root, true)
	return s.out
}

func readDeviceTree(path string) (*dtNode, []byte, error) {
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil, nil, err
	}
	b := raw
	if len(b) > 0 && b[0] == 0x30 {
		if b, err = im4pPayload(b); err != nil {
			return nil, nil, err
		}
	}
	dt, err := parseDT(b)
	return dt, raw, err
}

func makeRegistry(devicetree, out string, camera bool) error {
	dt, _, err := readDeviceTree(devicetree)
	if err != nil {
		return err
	}
	var reg *regNode
	if isMacTree(dt) {
		reg = buildMacRegistry(dt)
	} else {
		reg = buildRegistry(dt, camera)
	}
	return os.WriteFile(out, serializeRegistry(nodeValue(reg)), 0o644)
}

const registryVersion = "21\n"

const watchRegistryVersion = "3.9\n"

const macRegistryVersion = "mac-15\n"

const padRegistryVersion = "pad-13\n"

func stampFor(dt *dtNode) string {
	if m, _ := dt.prop("model"); strings.HasPrefix(cstr(m), "Watch") {
		return watchRegistryVersion
	} else if strings.HasPrefix(cstr(m), "Mac") {
		return macRegistryVersion
	} else if strings.HasPrefix(cstr(m), "iPad") {
		return padRegistryVersion
	} else if cstr(m) == "HomeAccessory17,1" {
		return "homeview-3\n"
	} else if cstr(m) == "AppleTV14,1" {
		return "tv-4\n"
	} else if cstr(m) == visionDevice {
		return "vision-4\n"
	}
	return registryVersion
}

const (
	registryDir   = "System/Library/Caches/idroid"
	registryFile  = "registry.bin"
	registryStamp = "registry.version"
	registryTree  = "DeviceTree"
)

func refreshRegistry(root, tree string) (bool, error) {
	dir := filepath.Join(root, registryDir)
	stamp, err := os.ReadFile(filepath.Join(dir, registryStamp))
	if err != nil && !os.IsNotExist(err) {
		return false, err
	}
	_, regErr := readRegistry(filepath.Join(dir, registryFile))
	regOK := regErr == nil
	dt, _, keptErr := readDeviceTree(filepath.Join(dir, registryTree))
	if keptErr == nil {
		if regOK && string(stamp) == stampFor(dt) {
			return false, nil
		}
		if err := writeRegistry(root, dir, dt, nil); err != nil {
			return true, err
		}
		clearMobileGestaltCache(root)
		return true, nil
	}
	if regOK && err == nil && string(stamp) == registryVersion {
		return false, nil
	}
	if tree != "" {
		if err := installRegistry(root, tree); err != nil {
			return true, err
		}
		clearMobileGestaltCache(root)
		return true, nil
	}
	if !os.IsNotExist(keptErr) {
		return false, fmt.Errorf("read retained device tree: %w", keptErr)
	}
	if !regOK {
		return false, fmt.Errorf("registry.bin is missing or invalid (%w) and no device tree is available", regErr)
	}
	switch string(stamp) {
	case "", "1\n", "2\n", "3\n", "4\n", "5\n", "6\n", "7\n", "8\n", "9\n", "10\n", "11\n", "12\n", "13\n", "14\n", "15\n", "16\n", "17\n", "18\n", "19\n", "20\n":
		if err := migrateRegistry(root, dir); err != nil {
			return true, err
		}
		clearMobileGestaltCache(root)
		return true, nil
	default:
		return false, fmt.Errorf("cannot migrate registry version %q without its device tree", stamp)
	}
}

func clearMobileGestaltCache(root string) {
	if fi, err := os.Lstat(root); err != nil || !fi.IsDir() {
		return
	}
	removeGuestRegularFile(root, "private", "var", "mobile", "Library", "Caches", "com.apple.MobileGestalt.plist")
	sg := walkRealDirs(root, "private", "var", "containers", "Shared", "SystemGroup")
	if sg == "" {
		return
	}
	entries, err := os.ReadDir(sg)
	if err != nil {
		if !os.IsNotExist(err) {
			fmt.Fprintf(os.Stderr, "fwprep: cannot scan SystemGroup for MobileGestalt cache: %v\n", err)
		}
		return
	}
	for _, entry := range entries {
		group := filepath.Join(sg, entry.Name())
		if fi, err := os.Lstat(group); err != nil || !fi.IsDir() {
			continue
		}
		removeGuestRegularFile(group, "Library", "Caches", "com.apple.MobileGestalt.plist")
	}
}

func walkRealDirs(base string, dirs ...string) string {
	fi, err := os.Lstat(base)
	if err != nil || !fi.IsDir() {
		return ""
	}
	cur := base
	for _, d := range dirs {
		cur = filepath.Join(cur, d)
		fi, err := os.Lstat(cur)
		if err != nil || !fi.IsDir() {
			return ""
		}
	}
	return cur
}

func removeGuestRegularFile(base string, components ...string) {
	if len(components) == 0 {
		return
	}
	dir := walkRealDirs(base, components[:len(components)-1]...)
	if dir == "" {
		return
	}
	target := filepath.Join(dir, components[len(components)-1])
	fi, err := os.Lstat(target)
	if err != nil {
		if !os.IsNotExist(err) {
			fmt.Fprintf(os.Stderr, "fwprep: cannot inspect MobileGestalt cache %s: %v\n", target, err)
		}
		return
	}
	if !fi.Mode().IsRegular() {
		return
	}
	if err := os.Remove(target); err != nil && !os.IsNotExist(err) {
		fmt.Fprintf(os.Stderr, "fwprep: cannot remove MobileGestalt cache %s: %v\n", target, err)
	}
}

func installRegistry(root, tree string) error {
	dt, raw, err := readDeviceTree(tree)
	if err != nil {
		return err
	}
	dir := filepath.Join(root, registryDir)
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return err
	}
	return writeRegistry(root, dir, dt, raw)
}

func writeRegistry(root, dir string, dt *dtNode, keepTree []byte) error {
	if keepTree != nil {
		if err := writeFileAtomic(filepath.Join(dir, registryTree), keepTree); err != nil {
			return err
		}
	}
	if err := writeIdentity(dir, dt); err != nil {
		return err
	}
	devID, err := loadDeviceIdentity(root)
	if err != nil && !errors.Is(err, errMalformedDeviceIdentity) {
		return fmt.Errorf("device identity: %w", err)
	}
	var reg *regNode
	if isMacTree(dt) {
		reg = buildMacRegistryWithIdentity(dt, devID)
	} else {
		reg = buildRegistryWithIdentity(dt, false, devID)
	}
	return writeRegistryAndStamp(dir, nodeValue(reg), stampFor(dt))
}

func writeRegistryAndStamp(dir string, v value, stamp string) error {
	if err := writeFileAtomic(filepath.Join(dir, registryFile), serializeRegistry(v)); err != nil {
		return err
	}
	return writeFileAtomic(filepath.Join(dir, registryStamp), []byte(stamp))
}

func writeFileAtomic(path string, data []byte) error {
	return writeFileAtomicMode(path, data, 0o644)
}

func writeFileAtomicMode(path string, data []byte, mode os.FileMode) error {
	return writeFileAtomicWithXattrs(path, data, mode, nil)
}

func writeFileAtomicWithXattrs(path string, data []byte, mode os.FileMode, xattrs map[string][]byte) error {
	tmp, err := os.CreateTemp(filepath.Dir(path), filepath.Base(path)+".tmp-*")
	if err != nil {
		return err
	}
	defer os.Remove(tmp.Name())
	if err := tmp.Chmod(mode); err != nil {
		tmp.Close()
		return err
	}
	for name, val := range xattrs {
		if err := unix.Fsetxattr(int(tmp.Fd()), name, val, 0); err != nil &&
			err != unix.ENOTSUP && err != unix.EOPNOTSUPP && err != unix.ENOSYS {
			tmp.Close()
			return err
		}
	}
	_, writeErr := tmp.Write(data)
	var syncErr error
	if writeErr == nil {
		syncErr = tmp.Sync()
	}
	closeErr := tmp.Close()
	if writeErr != nil {
		return writeErr
	}
	if syncErr != nil {
		return syncErr
	}
	if closeErr != nil {
		return closeErr
	}
	return os.Rename(tmp.Name(), path)
}

func registryCmd(args []string) error {
	fl := flag.NewFlagSet("registry", flag.ExitOnError)
	root := fl.String("root", "", "the root whose registry to make again if an older fwprep made it")
	camera := fl.Bool("camera", false, "include the experimental D27 camera and preview scaler in an output registry")
	fl.Parse(args)
	if *root != "" {
		if *camera || fl.NArg() > 1 {
			usage()
		}
		made, err := refreshRegistry(*root, fl.Arg(0))
		if made {
			fmt.Println("registry: made again")
		}
		return err
	}
	if fl.NArg() != 2 {
		usage()
	}
	return makeRegistry(fl.Arg(0), fl.Arg(1), *camera)
}
