// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bufio"
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"math"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"sync/atomic"
	"syscall"
	"time"
	"unicode/utf16"

	apfs "github.com/blacktop/go-apfs"
	"github.com/blacktop/go-apfs/types"
	"golang.org/x/sys/unix"
)

func dmgCmd(args []string) error {
	if len(args) != 2 {
		usage()
	}
	if err := endWithParent(); err != nil {
		return err
	}
	source, err := os.Open(args[0])
	if err != nil {
		return err
	}
	defer source.Close()
	q, err := imageQuarantine(int(source.Fd()))
	if err != nil {
		return err
	}
	disk, size, closer, err := openDiskImage(source)
	if err != nil {
		return err
	}
	if closer != nil {
		defer closer()
	}
	dest := args[1]
	if part, n, ok := hfsPartition(disk, size); ok {
		v, err := openHFS(part, n)
		if err != nil {
			return fmt.Errorf("%s: %w", args[0], err)
		}
		if err := v.extract(dest, q); err != nil {
			return err
		}
		bs := int64(v.blockSize)
		fmt.Printf("capacity %d %d\n", int64(v.total)*bs, int64(v.free)*bs)
		fmt.Printf("volume %s\n", v.name)
		return nil
	}
	part, n, err := apfsPartition(disk, size)
	if err != nil {
		return fmt.Errorf("%s: no HFS+ or APFS volume: %w", args[0], err)
	}
	img := &image{path: args[0], source: part, size: n}
	need, used, err := apfsUsed(img)
	if err != nil {
		return err
	}
	if err := checkSpace(dest, need); err != nil {
		return err
	}
	if err := extract(img, "", dest, extractOptions{meta: true, quarantine: q}, nil); err != nil {
		return err
	}
	if err := markDownload(dest, q); err != nil {
		return err
	}
	name := strings.TrimSuffix(filepath.Base(args[0]), filepath.Ext(args[0]))
	if r, err := img.reader(); err == nil {
		if vn := r.VolumeName(); vn != "" {
			name = vn
		}
	}
	fmt.Printf("capacity %d %d\n", n, max(n-used, 0))
	fmt.Printf("volume %s\n", name)
	return nil
}

func markDownload(path string, q []byte) error {
	if q != nil {
		if err := unix.Lsetxattr(path, quarantineAttr, q, 0); err != nil {
			return fmt.Errorf("quarantine %s: %w", path, err)
		}
	}
	return nil
}

func openDiskImage(f *os.File) (io.ReaderAt, int64, func(), error) {
	path := f.Name()
	info, err := f.Stat()
	if err != nil {
		return nil, 0, nil, err
	}
	if info.IsDir() {
		d, err := openSparseBundle(path)
		if err != nil {
			return nil, 0, nil, fmt.Errorf("%s: %w", path, err)
		}
		return d, d.Size(), func() { d.Close() }, nil
	}
	size := info.Size()
	head, tail := make([]byte, 8), make([]byte, 8)
	f.ReadAt(head, 0)
	if size >= 8 {
		f.ReadAt(tail, size-8)
	}
	if string(head) == "encrcdsa" || string(tail) == "cdsaencr" {
		return nil, 0, nil, fmt.Errorf("%s: encrypted disk images are not supported", filepath.Base(path))
	}
	if isSparseImage(f) {
		d, err := openSparseImage(f, size)
		if err != nil {
			return nil, 0, nil, fmt.Errorf("%s: %w", path, err)
		}
		return d, d.Size(), nil, nil
	}
	if isUDIF(f, size) {
		d, err := openUDIF(f, size)
		if err != nil {
			return nil, 0, nil, fmt.Errorf("%s: %w", path, err)
		}
		return d, d.Size(), nil, nil
	}
	return f, size, nil, nil
}

func apfsUsed(img *image) (need, used int64, err error) {
	r, err := img.reader()
	if err != nil {
		return 0, 0, err
	}
	top, err := r.Lookup("")
	if err != nil {
		return 0, 0, err
	}
	return apfsNeed(r, top.ID)
}

func apfsNeed(r volumeReader, top uint64) (need, used int64, err error) {
	sizes := map[uint64]int64{}
	walked := map[uint64]bool{}
	var walk func(id uint64, depth int) error
	walk = func(id uint64, depth int) error {
		if depth > 256 {
			return errors.New("APFS folders too deep")
		}
		if walked[id] {
			return errors.New("an APFS folder in two places")
		}
		walked[id] = true
		entries, err := r.ReadDirID(id)
		if err != nil {
			return err
		}
		for _, e := range entries {
			need = addNeed(need, 4096)
			used = addNeed(used, 4096)
			switch e.Type {
			case uint16(types.DT_DIR):
				if err := walk(e.ID, depth+1); err != nil {
					return err
				}
			case uint16(types.DT_REG):
				size, ok := sizes[e.ID]
				if !ok {
					if f, err := r.OpenFileID(e.ID); err == nil && f != nil {
						size = addNeed(f.Size, 4095) &^ 4095
					}
					sizes[e.ID] = size
					used = addNeed(used, size)
				}
				need = addNeed(need, size)
			}
		}
		return nil
	}
	err = walk(top, 0)
	return need, used, err
}

var hfsGUID = []byte{0x00, 0x53, 0x46, 0x48, 0x00, 0x00, 0xaa, 0x11, 0xaa, 0x11, 0x00, 0x30, 0x65, 0x43, 0xec, 0xac}

func isHFSVolume(disk io.ReaderAt, off int64) bool {
	sig := make([]byte, 2)
	if _, err := disk.ReadAt(sig, off+1024); err != nil {
		return false
	}
	return string(sig) == "H+" || string(sig) == "HX"
}

func hfsPartition(disk io.ReaderAt, size int64) (io.ReaderAt, int64, bool) {
	be, le := binary.BigEndian, binary.LittleEndian
	sector := make([]byte, 512)
	section := func(first, count uint64) (io.ReaderAt, int64, bool) {
		if count == 0 || first > uint64(size)/512 || count > uint64(size)/512-first {
			return nil, 0, false
		}
		off, n := int64(first*512), int64(count*512)
		if !isHFSVolume(disk, off) {
			return nil, 0, false
		}
		return io.NewSectionReader(disk, off, n), n, true
	}
	if _, err := disk.ReadAt(sector, 0); err == nil && string(sector[:2]) == "ER" {
		bs := uint64(be.Uint16(sector[2:]))
		if bs == 0 || bs%512 != 0 {
			bs = 512
		}
		entry := make([]byte, 512)
		count := uint64(1)
		for i := uint64(1); i <= count && i < 64; i++ {
			if _, err := disk.ReadAt(entry, int64(i*bs)); err != nil || string(entry[:2]) != "PM" {
				break
			}
			count = uint64(be.Uint32(entry[4:]))
			start, blocks := uint64(be.Uint32(entry[8:])), uint64(be.Uint32(entry[12:]))
			kind := strings.TrimRight(string(entry[48:80]), "\x00")
			if kind == "Apple_HFS" || kind == "Apple_HFSX" {
				if r, n, ok := section(start*bs/512, blocks*bs/512); ok {
					return r, n, true
				}
			}
		}
	}
	hdr := make([]byte, 92)
	if _, err := disk.ReadAt(hdr, 512); err == nil && string(hdr[:8]) == "EFI PART" {
		table := le.Uint64(hdr[72:])
		count := uint64(le.Uint32(hdr[80:]))
		esize := uint64(le.Uint32(hdr[84:]))
		if esize >= 128 && count <= 1024 && table < uint64(size)/512 {
			e := make([]byte, 48)
			for i := uint64(0); i < count; i++ {
				if _, err := disk.ReadAt(e, int64(table*512+i*esize)); err != nil {
					break
				}
				if string(e[:16]) != string(hfsGUID) {
					continue
				}
				first, last := le.Uint64(e[32:]), le.Uint64(e[40:])
				if last >= first {
					if r, n, ok := section(first, last-first+1); ok {
						return r, n, true
					}
				}
			}
		}
	}
	if _, err := disk.ReadAt(sector, 0); err == nil && sector[510] == 0x55 && sector[511] == 0xaa {
		for i := 0; i < 4; i++ {
			p := sector[446+16*i:]
			if p[4] == 0xaf {
				if r, n, ok := section(uint64(le.Uint32(p[8:])), uint64(le.Uint32(p[12:]))); ok {
					return r, n, true
				}
			}
		}
	}
	if isHFSVolume(disk, 0) {
		return disk, size, true
	}
	return nil, 0, false
}

type hfsExtent struct{ start, count uint32 }

type hfsFork struct {
	v       *hfsVolume
	size    int64
	extents []hfsExtent
}

func (f *hfsFork) ReadAt(p []byte, off int64) (int, error) {
	if f.size < 0 {
		return 0, errors.New("HFS+ fork with negative size")
	}
	if off < 0 {
		return 0, io.EOF
	}
	bs := int64(f.v.blockSize)
	n := 0
	for n < len(p) {
		pos := off + int64(n)
		if pos >= f.size {
			return n, io.EOF
		}
		var base int64
		found := false
		for _, e := range f.extents {
			length := int64(e.count) * bs
			if pos < base+length {
				k := int(min(int64(len(p)-n), base+length-pos, f.size-pos))
				at := int64(e.start)*bs + pos - base
				m, err := f.v.disk.ReadAt(p[n:n+k], at)
				n += m
				if m < k {
					if err == nil || err == io.EOF {
						err = io.ErrUnexpectedEOF
					}
					return n, err
				}
				found = true
				break
			}
			base += length
		}
		if !found {
			return n, errors.New("HFS+ fork shorter than its size")
		}
	}
	return n, nil
}

type hfsVolume struct {
	disk      io.ReaderAt
	size      int64
	blockSize uint32
	total     uint32
	free      uint32
	name      string
	overflow  map[uint64][]hfsExtent
	catalog   *hfsFork
	attrs     *hfsFork
}

func hfsForkData(b []byte) (int64, uint32, []hfsExtent) {
	be := binary.BigEndian
	size := int64(be.Uint64(b))
	blocks := be.Uint32(b[12:])
	var ext []hfsExtent
	for i := 0; i < 8; i++ {
		e := hfsExtent{be.Uint32(b[16+8*i:]), be.Uint32(b[20+8*i:])}
		if e.count == 0 {
			break
		}
		ext = append(ext, e)
	}
	return size, blocks, ext
}

func (v *hfsVolume) fork(b []byte, id uint32, forkType uint8) *hfsFork {
	size, blocks, ext := hfsForkData(b)
	var have uint32
	for _, e := range ext {
		have += e.count
	}
	if have < blocks && v.overflow != nil {
		ext = append(ext, v.overflow[uint64(id)<<8|uint64(forkType)]...)
	}
	return &hfsFork{v: v, size: size, extents: ext}
}

func openHFS(disk io.ReaderAt, size int64) (*hfsVolume, error) {
	be := binary.BigEndian
	hdr := make([]byte, 512)
	if _, err := disk.ReadAt(hdr, 1024); err != nil {
		return nil, err
	}
	v := &hfsVolume{disk: disk, size: size, blockSize: be.Uint32(hdr[40:]), total: be.Uint32(hdr[44:]),
		free: be.Uint32(hdr[48:])}
	if v.blockSize < 512 || v.blockSize > 16<<20 || v.blockSize&(v.blockSize-1) != 0 {
		return nil, errors.New("HFS+ volume with a bad block size")
	}
	ext := v.fork(hdr[192:272], 3, 0)
	if ext.size < 0 {
		return nil, errors.New("HFS+ extents file with negative size")
	}
	if ext.size > 0 {
		v.overflow = map[uint64][]hfsExtent{}
		err := hfsWalkLeaves(ext, func(key, data []byte) error {
			if len(key) < 12 || len(data) < 64 {
				return nil
			}
			id, fork := be.Uint32(key[4:]), key[2]
			k := uint64(id)<<8 | uint64(fork)
			for i := 0; i < 8; i++ {
				e := hfsExtent{be.Uint32(data[8*i:]), be.Uint32(data[8*i+4:])}
				if e.count == 0 {
					break
				}
				v.overflow[k] = append(v.overflow[k], e)
			}
			return nil
		})
		if err != nil {
			return nil, fmt.Errorf("HFS+ extents file: %w", err)
		}
	}
	v.catalog = v.fork(hdr[272:352], 4, 0)
	a := v.fork(hdr[352:432], 8, 0)
	if a.size < 0 {
		return nil, errors.New("HFS+ attributes file with negative size")
	}
	if a.size > 0 {
		v.attrs = a
	}
	if v.catalog.size <= 0 {
		return nil, errors.New("HFS+ volume without a catalog")
	}
	return v, nil
}

func hfsWalkLeaves(t *hfsFork, fn func(key, data []byte) error) error {
	be := binary.BigEndian
	head := make([]byte, 512)
	if _, err := t.ReadAt(head, 0); err != nil && err != io.EOF {
		return err
	}
	nodeSize := int64(be.Uint16(head[32:]))
	first := be.Uint32(head[24:])
	if nodeSize < 512 || nodeSize > 65536 || nodeSize&(nodeSize-1) != 0 {
		return errors.New("B-tree with a bad node size")
	}
	maxNodes := t.size / nodeSize
	node := make([]byte, nodeSize)
	visited := make(map[uint32]struct{})
	for n := first; n != 0; n = be.Uint32(node[0:]) {
		if _, ok := visited[n]; ok || int64(len(visited)) >= maxNodes {
			return errors.New("B-tree leaf chain loops")
		}
		visited[n] = struct{}{}
		if _, err := t.ReadAt(node, int64(n)*nodeSize); err != nil {
			return err
		}
		if int8(node[8]) != -1 {
			return errors.New("B-tree leaf chain reaches a node that is not a leaf")
		}
		count := int(be.Uint16(node[10:]))
		end := nodeSize - 2*int64(count+1)
		if end < 14 {
			return errors.New("B-tree record count outside its node")
		}
		for i := 0; i < count; i++ {
			at := int64(be.Uint16(node[nodeSize-2*int64(i+1):]))
			if at < 14 || at+2 > end {
				return errors.New("B-tree record outside its node")
			}
			klen := int64(be.Uint16(node[at:]))
			if at+2+klen > end {
				return errors.New("B-tree key outside its node")
			}
			dataAt := at + 2 + klen
			dataAt += dataAt & 1
			if dataAt > end {
				return errors.New("B-tree record data outside its node")
			}
			next := end
			if i+1 < count {
				next = int64(be.Uint16(node[nodeSize-2*int64(i+2):]))
			}
			if next < dataAt || next > end {
				next = end
			}
			if err := fn(node[at:at+2+klen], node[dataAt:next]); err != nil {
				return err
			}
		}
	}
	return nil
}

func hfsTime(t uint32) time.Time { return time.Unix(int64(t)-2082844800, 0) }

func hfsName(b []byte) string {
	u := make([]uint16, len(b)/2)
	for i := range u {
		u[i] = binary.BigEndian.Uint16(b[2*i:])
	}
	return strings.ReplaceAll(string(utf16.Decode(u)), "/", ":")
}

type hfsEntry struct {
	id, parent uint32
	name       string
	folder     bool
	mode       uint16
	special    uint32
	ownerFlags uint8
	mtime      uint32
	kind       string
	finder     []byte
	data, rsrc []byte
}

type hfsAttr struct {
	name  string
	value []byte
	fork  *hfsFork
}

const (
	hfsRootID     = 2
	hfsCompressed = 0x20
	hfsMaxAttr    = 64 << 20
	hfsMaxEntries = 1 << 24

	decmpfsName  = "com.apple.decmpfs"
	resourceName = "com.apple.ResourceFork"
)

func (v *hfsVolume) readAttributes() (map[uint32][]*hfsAttr, error) {
	attrs := map[uint32][]*hfsAttr{}
	if v.attrs == nil {
		return attrs, nil
	}
	be := binary.BigEndian
	err := hfsWalkLeaves(v.attrs, func(key, data []byte) error {
		if len(key) < 14 || len(data) < 8 {
			return nil
		}
		id := be.Uint32(key[4:])
		n := int(be.Uint16(key[12:]))
		if 14+2*n > len(key) {
			return nil
		}
		name := hfsName(key[14 : 14+2*n])
		switch be.Uint32(data) {
		case 0x10:
			if len(data) < 16 {
				return nil
			}
			size := uint64(be.Uint32(data[12:]))
			if size > uint64(len(data)-16) {
				return nil
			}
			attrs[id] = append(attrs[id], &hfsAttr{name: name, value: append([]byte(nil), data[16:16+int(size)]...)})
		case 0x20:
			if len(data) < 88 {
				return nil
			}
			size, _, ext := hfsForkData(data[8:88])
			attrs[id] = append(attrs[id], &hfsAttr{name: name, fork: &hfsFork{v: v, size: size, extents: ext}})
		case 0x30:
			if len(data) < 72 {
				return nil
			}
			list := attrs[id]
			if len(list) == 0 || list[len(list)-1].name != name || list[len(list)-1].fork == nil {
				return nil
			}
			f := list[len(list)-1].fork
			for i := 0; i < 8; i++ {
				e := hfsExtent{be.Uint32(data[8+8*i:]), be.Uint32(data[12+8*i:])}
				if e.count == 0 {
					break
				}
				f.extents = append(f.extents, e)
			}
		}
		return nil
	})
	return attrs, err
}

func (a *hfsAttr) attrValue() ([]byte, error) {
	if a.fork == nil {
		return a.value, nil
	}
	if a.fork.size < 0 || a.fork.size > hfsMaxAttr {
		return nil, fmt.Errorf("attribute %s of %d bytes", a.name, a.fork.size)
	}
	b := make([]byte, a.fork.size)
	if _, err := a.fork.ReadAt(b, 0); err != nil && err != io.EOF {
		return nil, err
	}
	return b, nil
}

func findAttr(list []*hfsAttr, name string) *hfsAttr {
	for _, a := range list {
		if a.name == name {
			return a
		}
	}
	return nil
}

type hfsUnpack struct {
	quarantine []byte
	v          *hfsVolume
	attrs      map[uint32][]*hfsAttr
	children   map[uint32][]*hfsEntry
	inodes     map[uint32]*hfsEntry
	dirs       map[uint32]*hfsEntry
	dropped    atomic.Int64
}

func (u *hfsUnpack) compressed(e *hfsEntry) bool {
	return !e.folder && e.ownerFlags&hfsCompressed != 0 && findAttr(u.attrs[e.id], decmpfsName) != nil
}

func (u *hfsUnpack) size(e *hfsEntry) int64 {
	if u.compressed(e) {
		if b, err := findAttr(u.attrs[e.id], decmpfsName).attrValue(); err == nil {
			if _, n, err := decmpfsHeader(b); err == nil {
				if n > uint64(math.MaxInt64) {
					return math.MaxInt64
				}
				return int64(n)
			}
		}
		return 0
	}
	size, _, _ := hfsForkData(e.data)
	if size < 0 {
		return 0
	}
	return size
}

func addNeed(total, add int64) int64 {
	if add <= 0 {
		return total
	}
	if total > math.MaxInt64-add {
		return math.MaxInt64
	}
	return total + add
}

func (u *hfsUnpack) need(skip map[string]bool) int64 {
	var total int64
	entries := 0
	onPath := map[uint32]bool{}
	file := func(e *hfsEntry) {
		sz := u.size(e)
		if sz > math.MaxInt64-4095 {
			total = math.MaxInt64
			return
		}
		total = addNeed(total, (sz+4095)&^4095)
		if !u.compressed(e) {
			rs, _, _ := hfsForkData(e.rsrc)
			total = addNeed(total, rs)
		}
	}
	var walk func(id uint32)
	walk = func(id uint32) {
		onPath[id] = true
		defer delete(onPath, id)
		seen := map[string]bool{}
		for _, e := range u.children[id] {
			if id == hfsRootID && (skip[e.name] || strings.HasPrefix(e.name, "\x00")) {
				continue
			}
			if e.name == "" || e.name == "." || e.name == ".." || strings.ContainsRune(e.name, 0) || seen[e.name] {
				continue
			}
			seen[e.name] = true
			if entries++; entries > hfsMaxEntries {
				total = math.MaxInt64
				return
			}
			total = addNeed(total, 4096)
			switch {
			case e.folder:
				if !onPath[e.id] {
					walk(e.id)
				}
			case e.kind == "slnkrhap":
			case e.kind == "hlnkhfs+":
				if in := u.inodes[e.special]; in != nil {
					file(in)
				}
			case e.kind == "fdrpMACS":
				if target := u.dirs[e.special]; target != nil && !onPath[target.id] {
					walk(target.id)
				}
			default:
				file(e)
			}
		}
	}
	walk(hfsRootID)
	return total
}

func checkSpace(dest string, need int64) error {
	if need < 0 || need > math.MaxInt64-(64<<20) {
		return fmt.Errorf("not enough space to open the disk image: invalid size")
	}
	dir := filepath.Dir(filepath.Clean(dest))
	var st unix.Statfs_t
	if err := unix.Statfs(dir, &st); err != nil {
		return nil
	}
	free := int64(st.Bavail) * int64(st.Bsize)
	if need+64<<20 > free {
		return fmt.Errorf("not enough space to open the disk image: it needs %d MB, %d MB are free",
			(need+64<<20+(1<<20)-1)>>20, free>>20)
	}
	return nil
}

func (v *hfsVolume) extract(dest string, q []byte) error {
	be := binary.BigEndian
	u := &hfsUnpack{v: v, quarantine: q, children: map[uint32][]*hfsEntry{}, inodes: map[uint32]*hfsEntry{},
		dirs: map[uint32]*hfsEntry{}}
	byID := map[uint32]*hfsEntry{}
	err := hfsWalkLeaves(v.catalog, func(key, data []byte) error {
		if len(key) < 8 || len(data) < 2 {
			return nil
		}
		parent := be.Uint32(key[2:])
		nlen := int(be.Uint16(key[6:]))
		if 8+2*nlen > len(key) {
			return nil
		}
		name := hfsName(key[8 : 8+2*nlen])
		switch int16(be.Uint16(data)) {
		case 1, 2:
			folder := be.Uint16(data) == 1
			if (folder && len(data) < 88) || (!folder && len(data) < 248) {
				return nil
			}
			e := &hfsEntry{
				id: be.Uint32(data[8:]), parent: parent, name: name, folder: folder,
				ownerFlags: data[41], mode: be.Uint16(data[42:]), special: be.Uint32(data[44:]),
				mtime: be.Uint32(data[16:]), finder: append([]byte(nil), data[48:80]...),
			}
			if !folder {
				e.kind = string(data[48:56])
				e.data = append([]byte(nil), data[88:168]...)
				e.rsrc = append([]byte(nil), data[168:248]...)
			}
			u.children[parent] = append(u.children[parent], e)
			byID[e.id] = e
		case 3:
			if parent == hfsRootID && len(data) >= 10 {
				n := int(be.Uint16(data[8:]))
				if 10+2*n <= len(data) {
					v.name = hfsName(data[10 : 10+2*n])
				}
			}
		}
		return nil
	})
	if err != nil {
		return fmt.Errorf("HFS+ catalog: %w", err)
	}
	if v.name == "" {
		v.name = "Untitled"
	}
	if u.attrs, err = v.readAttributes(); err != nil {
		return fmt.Errorf("HFS+ attributes: %w", err)
	}
	for _, e := range u.children[hfsRootID] {
		if !e.folder {
			continue
		}
		var n uint32
		switch {
		case strings.HasPrefix(e.name, "\x00\x00\x00\x00HFS+ Private Data"):
			for _, f := range u.children[e.id] {
				if _, err := fmt.Sscanf(f.name, "iNode%d", &n); err == nil && !f.folder {
					u.inodes[n] = f
				}
			}
		case e.name == ".HFS+ Private Directory Data\r":
			for _, f := range u.children[e.id] {
				if _, err := fmt.Sscanf(f.name, "dir_%d", &n); err == nil && f.folder {
					u.dirs[n] = f
				}
			}
		}
	}
	skip := map[string]bool{
		".journal": true, ".journal_info_block": true, ".fseventsd": true, ".Trashes": true,
		".HFS+ Private Directory Data\r": true, ".Spotlight-V100": true,
	}
	if err := checkSpace(dest, u.need(skip)); err != nil {
		return err
	}
	old := syscall.Umask(0o022)
	defer syscall.Umask(old)
	if err := os.MkdirAll(dest, 0o755); err != nil {
		return err
	}
	type job struct {
		e    *hfsEntry
		path string
	}
	var (
		jobs     = make(chan job, 256)
		wg       sync.WaitGroup
		mu       sync.Mutex
		firstErr error
		linked   = map[uint32]string{}
		dirs     []job
		links    []job
	)
	fail := func(err error) {
		mu.Lock()
		if firstErr == nil {
			firstErr = err
		}
		mu.Unlock()
	}
	for i := 0; i < max(workers, 2); i++ {
		wg.Go(func() {
			for j := range jobs {
				if err := u.writeFile(j.e, j.path); err != nil {
					fail(err)
				}
			}
		})
	}
	onPath := map[uint32]bool{}
	var walk func(id uint32, dir string)
	walk = func(id uint32, dir string) {
		onPath[id] = true
		defer delete(onPath, id)
		seen := map[string]bool{}
		for _, e := range u.children[id] {
			if id == hfsRootID && (skip[e.name] || strings.HasPrefix(e.name, "\x00")) {
				continue
			}
			if e.name == "" || e.name == "." || e.name == ".." || strings.ContainsRune(e.name, 0) || seen[e.name] {
				continue
			}
			seen[e.name] = true
			p := filepath.Join(dir, e.name)
			switch {
			case e.folder:
				if onPath[e.id] {
					continue
				}
				if err := os.Mkdir(p, 0o755); err != nil {
					if os.IsExist(err) {
						fi, lerr := os.Lstat(p)
						if lerr != nil || !fi.IsDir() {
							fail(fmt.Errorf("%s: existing entry is not a directory", p))
							continue
						}
					} else {
						fail(err)
						continue
					}
				}
				walk(e.id, p)
				dirs = append(dirs, job{e, p})
			case e.kind == "slnkrhap":
				var target []byte
				fk := v.fork(e.data, e.id, 0)
				if fk.size > 0 && fk.size < 4096 {
					target = make([]byte, fk.size)
					if _, err := fk.ReadAt(target, 0); err != nil && err != io.EOF {
						fail(err)
						continue
					}
				}
				unlink(p)
				if err := os.Symlink(string(target), p); err != nil {
					fail(err)
				}
			case e.kind == "hlnkhfs+":
				links = append(links, job{e, p})
			case e.kind == "fdrpMACS":
				target := u.dirs[e.special]
				if target == nil || onPath[target.id] {
					continue
				}
				if err := os.Mkdir(p, 0o755); err != nil {
					if os.IsExist(err) {
						fi, lerr := os.Lstat(p)
						if lerr != nil || !fi.IsDir() {
							fail(fmt.Errorf("%s: existing entry is not a directory", p))
							continue
						}
					} else {
						fail(err)
						continue
					}
				}
				walk(target.id, p)
				cp := *target
				cp.name, cp.parent = e.name, e.parent
				dirs = append(dirs, job{&cp, p})
			default:
				jobs <- job{e, p}
			}
		}
	}
	walk(hfsRootID, dest)
	var again []job
	for _, l := range links {
		in := u.inodes[l.e.special]
		if in == nil {
			continue
		}
		if _, ok := linked[l.e.special]; ok {
			again = append(again, l)
			continue
		}
		linked[l.e.special] = l.path
		cp := *in
		cp.name, cp.parent = l.e.name, l.e.parent
		jobs <- job{&cp, l.path}
	}
	close(jobs)
	wg.Wait()
	if firstErr != nil {
		return firstErr
	}
	for _, l := range again {
		if err := linkOrCopy(linked[l.e.special], l.path); err != nil {
			return err
		}
		if err := markDownload(l.path, q); err != nil {
			return err
		}
	}
	for i := len(dirs) - 1; i >= 0; i-- {
		if err := u.finish(dirs[i].e, dirs[i].path); err != nil {
			return err
		}
	}
	if root := byID[hfsRootID]; root != nil {
		if err := u.finish(root, dest); err != nil {
			return err
		}
	} else if err := markDownload(dest, q); err != nil {
		return err
	}
	if n := u.dropped.Load(); n > 0 {
		fmt.Fprintf(os.Stderr, "fwprep: %d extended attributes (resource forks) too large for this file system left out\n", n)
	}
	return nil
}

func (u *hfsUnpack) writeFile(e *hfsEntry, path string) error {
	out, err := os.OpenFile(path, os.O_CREATE|os.O_TRUNC|os.O_WRONLY|syscall.O_NOFOLLOW, 0o644)
	if err != nil {
		return err
	}
	if u.compressed(e) {
		var attr []byte
		attr, err = findAttr(u.attrs[e.id], decmpfsName).attrValue()
		if err == nil {
			rs := u.v.fork(e.rsrc, e.id, 0xff)
			w := bufio.NewWriterSize(out, 1<<20)
			err = decmpfsWrite(w, attr, rs, rs.size)
			if ferr := w.Flush(); err == nil {
				err = ferr
			}
		}
	} else {
		fk := u.v.fork(e.data, e.id, 0)
		if fk.size < 0 {
			err = errors.New("HFS+ fork with negative size")
		} else {
			buf := make([]byte, 1<<20)
			_, err = io.CopyBuffer(out, io.NewSectionReader(fk, 0, fk.size), buf)
		}
	}
	if cerr := out.Close(); err == nil {
		err = cerr
	}
	if err != nil {
		return fmt.Errorf("%s: %w", path, err)
	}
	return u.finish(e, path)
}

func (u *hfsUnpack) setAttr(path, name string, value []byte) {
	if u.quarantine != nil && name == "com.apple.quarantine" {
		return
	}
	err := unix.Setxattr(path, "user."+name, value, 0)
	if err == unix.E2BIG || err == unix.ENOSPC || err == unix.ERANGE {
		u.dropped.Add(1)
	}
}

func (u *hfsUnpack) finish(e *hfsEntry, path string) error {
	if err := markDownload(path, u.quarantine); err != nil {
		return err
	}
	folder := e.folder
	mode := uint32(e.mode) & 0o7777
	if e.mode&0o170000 == 0 {
		mode = 0o644
		if folder {
			mode = 0o755
		}
	}
	if fi := finderInfo(e.finder); fi != nil {
		u.setAttr(path, "com.apple.FinderInfo", fi)
	}
	compressed := u.compressed(e)
	for _, a := range u.attrs[e.id] {
		if a.name == decmpfsName || a.name == "com.apple.FinderInfo" ||
			(a.name == resourceName && compressed) {
			continue
		}
		if v, err := a.attrValue(); err == nil {
			u.setAttr(path, strings.ReplaceAll(a.name, ":", "/"), v)
		}
	}
	if !folder && !compressed && len(e.rsrc) == 80 {
		if rs := u.v.fork(e.rsrc, e.id, 0xff); rs.size > 0 && rs.size <= hfsMaxAttr {
			b := make([]byte, rs.size)
			if _, err := rs.ReadAt(b, 0); err == nil || err == io.EOF {
				u.setAttr(path, resourceName, b)
			}
		}
	}
	mode &= 0o777
	host := mode | 0o600
	if folder {
		host |= 0o700
	}
	os.Chmod(path, os.FileMode(host&0o777))
	if host != mode {
		var b [2]byte
		binary.LittleEndian.PutUint16(b[:], uint16(mode))
		unix.Setxattr(path, "user.idroid.mode", b[:], 0)
	}
	if e.mtime != 0 {
		t := hfsTime(e.mtime)
		os.Chtimes(path, t, t)
	}
	return nil
}

func finderInfo(b []byte) []byte {
	if len(b) != 32 {
		return nil
	}
	fi := append([]byte(nil), b...)
	clear(fi[16:24])
	clear(fi[28:32])
	clearUnsetFinderLocation(fi)
	if allZero(fi) {
		return nil
	}
	return fi
}

func clearUnsetFinderLocation(fi []byte) {
	if len(fi) == 32 && fi[10] == 0xff && fi[11] == 0xff && fi[12] == 0xff && fi[13] == 0xff {
		clear(fi[10:14])
	}
}

func allZero(b []byte) bool {
	for _, c := range b {
		if c != 0 {
			return false
		}
	}
	return true
}

var errHFS = errors.New("invalid HFS+ catalog")

type appHFSVolume struct {
	hfsVolume
	children map[uint64][]apfs.Entry
	files    map[uint64][]byte
	attrDesc []byte
	xattrs   map[uint32][]*hfsAttr
}

func hfsCatalog(d *udif) (*appHFSVolume, error) {
	be := binary.BigEndian
	if len(d.ranges) > 256 {
		return nil, errDMGFormat
	}
	for _, part := range d.ranges {
		if part.length < 1536 || part.start > d.size-part.length {
			continue
		}
		vol := io.NewSectionReader(d, part.start, part.length)
		var hdr [512]byte
		if _, err := vol.ReadAt(hdr[:], 1024); err != nil {
			return nil, err
		}
		sig := string(hdr[:2])
		if sig != "H+" && sig != "HX" {
			continue
		}
		v := &appHFSVolume{hfsVolume: hfsVolume{disk: vol, blockSize: be.Uint32(hdr[40:]), total: be.Uint32(hdr[44:])},
			children: make(map[uint64][]apfs.Entry),
			files:    make(map[uint64][]byte),
			attrDesc: hdr[352:432]}
		if int64(v.blockSize) < 512 || int64(v.blockSize)&(int64(v.blockSize)-1) != 0 || int64(v.total) > part.length/int64(v.blockSize) {
			return nil, errHFS
		}
		catalog, err := v.fork(hdr[272:352])
		if err != nil {
			return nil, err
		}
		if err := v.readCatalog(catalog); err != nil {
			return nil, err
		}
		return v, nil
	}
	return nil, errDMGFormat
}

func (v *appHFSVolume) fork(desc []byte) (*hfsFork, error) {
	size, blocks, extents := hfsForkData(desc)
	if blocks > v.total || size < 0 || size > int64(blocks)*int64(v.blockSize) {
		return nil, errHFS
	}
	for i, e := range extents {
		if blocks == 0 {
			extents = extents[:i]
			break
		}
		if e.count > blocks || e.start > v.total-e.count {
			return nil, errHFS
		}
		blocks -= e.count
	}
	if blocks != 0 {
		return nil, fmt.Errorf("%w: overflow extents", errDMGFormat)
	}
	return &hfsFork{v: &v.hfsVolume, size: size, extents: extents}, nil
}

func (v *appHFSVolume) readCatalog(cat *hfsFork) error {
	be := binary.BigEndian
	var header [40]byte
	if _, err := cat.ReadAt(header[:], 0); err != nil {
		return err
	}
	left := be.Uint32(header[20:])
	first, last := be.Uint32(header[24:]), be.Uint32(header[28:])
	size, total := int64(be.Uint16(header[32:])), be.Uint32(header[36:])
	if header[8] != 1 || size < 4096 || size > 32768 || size&(size-1) != 0 ||
		size*int64(total) > cat.size || first == 0 || last == 0 || left > 200000 {
		return errHFS
	}
	ids := make(map[uint32]bool)
	var prev uint32
	var scanned int64
	for index := first; index != 0; {
		scanned += size
		if index >= total || scanned > 96<<20 {
			return errHFS
		}
		node := make([]byte, size)
		if _, err := cat.ReadAt(node, int64(index)*size); err != nil {
			return err
		}
		n := int(be.Uint16(node[10:]))
		next := be.Uint32(node[:])
		if node[8] != 0xff || be.Uint32(node[4:]) != prev || n == 0 || uint32(n) > left ||
			(index == last) != (next == 0) || 14+2*(n+1) > len(node) {
			return errHFS
		}
		left -= uint32(n)
		offset := func(i int) int { return int(be.Uint16(node[len(node)-2*(i+1):])) }
		for i := 0; i < n; i++ {
			a, b := offset(i), offset(i+1)
			if a < 14 || b < a+10 || b > len(node)-2*(n+1) {
				return errHFS
			}
			rec := node[a:b]
			key := int(be.Uint16(rec)) + 2
			chars := int(be.Uint16(rec[6:]))
			if chars > 255 || key != 8+chars*2 || key > len(rec)-2 {
				return errHFS
			}
			entry := rec[key:]
			kind := be.Uint16(entry)
			if kind == 3 || kind == 4 {
				continue
			}
			if (kind != 1 && kind != 2) || len(entry) < 88 || (kind == 2 && len(entry) < 248) || chars == 0 {
				return errHFS
			}
			parent, id := be.Uint32(rec[2:]), be.Uint32(entry[8:])
			if id < 2 || ids[id] || (id == 2 && parent != 1) {
				return errHFS
			}
			ids[id] = true
			units := make([]uint16, chars)
			for j := range units {
				units[j] = be.Uint16(rec[8+2*j:])
			}
			item := apfs.Entry{ID: uint64(id), Name: string(utf16.Decode(units)), Type: uint16(types.DT_DIR)}
			if kind == 2 {
				item.Type = be.Uint16(entry[42:]) >> 12
				if item.Type == 0 {
					item.Type = uint16(types.DT_REG)
				}
				if item.Type == uint16(types.DT_DIR) {
					return errHFS
				}
				v.files[item.ID] = entry[:248]
			}
			v.children[uint64(parent)] = append(v.children[uint64(parent)], item)
		}
		prev, index = index, next
	}
	if left != 0 || !ids[2] {
		return errHFS
	}
	return nil
}

func (v *appHFSVolume) ReadDirID(id uint64) ([]apfs.Entry, error) {
	return v.children[id], nil
}

func (v *appHFSVolume) open(item apfs.Entry) (appFile, error) {
	be := binary.BigEndian
	r := v.files[item.ID]
	if len(r) < 248 || string(r[48:56]) == "hlnkhfs+" || string(r[48:56]) == "fdrpMACS" {
		return appFile{}, errDMGFormat
	}
	if r[41]&hfsCompressed != 0 && item.Type == uint16(types.DT_REG) {
		return v.openCompressed(uint32(item.ID), r)
	}
	if r[41]&hfsCompressed != 0 || be.Uint64(r[168:]) != 0 {
		return appFile{}, errDMGFormat
	}
	fork, err := v.fork(r[88:168])
	if err != nil {
		return appFile{}, err
	}
	return appFile{ReaderAt: fork, size: fork.size, executable: be.Uint16(r[42:])&0111 != 0}, nil
}

func (v *appHFSVolume) openCompressed(id uint32, r []byte) (appFile, error) {
	be := binary.BigEndian
	if v.xattrs == nil {
		tree, err := v.fork(v.attrDesc)
		if err != nil {
			return appFile{}, err
		}
		if tree.size == 0 || tree.size > 96<<20 {
			return appFile{}, errDMGFormat
		}
		v.attrs = tree
		if v.xattrs, err = v.readAttributes(); err != nil {
			return appFile{}, err
		}
	}
	a := findAttr(v.xattrs[id], decmpfsName)
	if a == nil {
		return appFile{}, errDMGFormat
	}
	attr, err := a.attrValue()
	if err != nil {
		return appFile{}, err
	}
	kind, size, err := decmpfsHeader(attr)
	if err != nil {
		return appFile{}, err
	}
	rsrc, err := v.fork(r[168:248])
	if err != nil {
		return appFile{}, err
	}
	if rsrc.size != 0 && !decmpfsInResource(kind) {
		return appFile{}, errDMGFormat
	}
	return appFile{size: int64(size), executable: be.Uint16(r[42:])&0111 != 0,
		unpack: func(w io.Writer) error { return decmpfsWrite(w, attr, rsrc, rsrc.size) }}, nil
}
