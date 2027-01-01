// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"flag"
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"time"

	apfs "github.com/blacktop/go-apfs"
	"github.com/blacktop/go-apfs/types"
	"github.com/blacktop/go-plist"
)

const (
	ipswSize       = 11435790353
	systemImage    = "141-10327-223.dmg.aea"
	systemSize     = 8388608000
	cryptexImage   = "141-09773-235.dmg.aea"
	cryptexSize    = 2415919104
	deviceTree     = "DeviceTree.d27ap.im4p"
	deviceTreeDir  = "Firmware/all_flash/"
	deviceTreeSize = 51568
)

const (
	appCryptexImage = "141-08824-252.dmg"
	appCryptexSize  = 16777216
)

type firmwareSet struct {
	ipswSize        int64
	systemImage     string
	systemSize      uint64
	cryptexImage    string
	cryptexSize     uint64
	appCryptexImage string
	appCryptexSize  uint64
	deviceTree      string
	deviceTreeSize  uint64
	ota             string
	otaSize         int64
}

const (
	phoneDevice  = "iPhone14,7"
	phone18      = "iPhone14,7@18.6.2"
	macDevice    = "MacBookAir10,1"
	tvDevice     = "AppleTV14,1"
	visionDevice = "RealityDevice14,1"
	visionBuild  = "24N124"
)

var firmwares = map[string]firmwareSet{
	visionDevice: {
		ipswSize: 13021336589, systemImage: "141-17569-169.dmg.aea", systemSize: 12348030976,
		deviceTree: "DeviceTree.n301ap.im4p", deviceTreeSize: 47079,
	},
	phoneDevice: {ipswSize, systemImage, systemSize, cryptexImage, cryptexSize, appCryptexImage, appCryptexSize, deviceTree, deviceTreeSize, "", 0},
	phone18: {9178153651, "043-19442-102.dmg.aea", 6979321856, "043-19195-102.dmg.aea", 1677721600,
		"043-18958-102.dmg", 16777216, deviceTree, 50862, "", 0},
	"Watch7,1": {5578255034, "141-08453-168.dmg.aea", 5033164800, "", 0, "", 0, "DeviceTree.n207sap.im4p", 39613, "", 0},
	macDevice: {25595954706, "141-12228-174.dmg.aea", 11274289152, "141-12293-176.dmg.aea", 2415919104, "141-12233-179.dmg", 54525952, "DeviceTree.j313ap.im4p", 43208, "", 0},
	"iPad14,1": {11076975641, "141-10472-224.dmg.aea", 8053063680, "141-09336-234.dmg.aea", 2415919104, appCryptexImage, appCryptexSize, "DeviceTree.j310ap.im4p", 40079, "", 0},
	"HomeAccessory17,1": {8534079936, "141-74088-081.dmg.aea", 7449083904, "", 0, "", 0, "DeviceTree.j490ap.im4p", 48817, "", 0},
	tvDevice: {
		deviceTree: "DeviceTree.j255ap.im4p",
		ota:        "e5684ea174d0f327dbd3b8ecb297520eb0aa24f6d6d0a79facce1273800e80b3.aea",
		otaSize:    4966055936,
	},
}

func (f firmwareSet) members() []ipswMember {
	m := []ipswMember{{deviceTreeDir + f.deviceTree, f.deviceTreeSize, false}}
	if f.appCryptexImage != "" {
		m = append(m, ipswMember{f.appCryptexImage, f.appCryptexSize, false})
	}
	if f.cryptexImage != "" {
		m = append(m, ipswMember{f.cryptexImage, f.cryptexSize, true})
	}
	return append(m, ipswMember{f.systemImage, f.systemSize, true})
}

const (
	iosCacheDir = "System/Library/Caches/com.apple.dyld"
	macCacheDir = "System/Library/dyld"
)

func installEntries(system bool, cacheDir string) entryFilter {
	return func(dir string, entries []apfs.Entry) []apfs.Entry {
		if system && dir == "" {
			return slices.DeleteFunc(entries, func(e apfs.Entry) bool { return e.Name == ".file" })
		}
		if cacheDir == "" || dir != cacheDir {
			return entries
		}
		entries = slices.DeleteFunc(entries, func(e apfs.Entry) bool {
			return e.Type == uint16(types.DT_REG) && discardCacheFile(e.Name)
		})
		for i, e := range entries {
			if strings.HasSuffix(e.Name, ".dyldlinkedit") {
				entries[0], entries[i] = entries[i], entries[0]
				break
			}
		}
		return entries
	}
}

func installOptions(dest string, system bool, cacheDir string, host Options) extractOptions {
	opts := extractOptions{filter: installEntries(system, cacheDir)}
	if cacheDir != "" {
		prefix := filepath.Join(dest, cacheDir) + "/"
		opts.afterWrite = func(path string) error {
			if name, ok := strings.CutPrefix(path, prefix); ok && cacheFileName.MatchString(name) {
				return prepareCacheFile(path, host, false)
			}
			return nil
		}
	}
	return opts
}

func openLocal(source *os.File, fw firmwareSet, img func(string) string, treePath string) (func(string) (*image, error), error) {
	archive, err := openLocalIPSW(source, fw)
	if err != nil {
		return nil, err
	}
	tree, err := archive.tree()
	if err != nil {
		return nil, err
	}
	if err := os.WriteFile(treePath, tree, 0600); err != nil {
		return nil, err
	}
	return func(name string) (*image, error) {
		if !archive.isStored(name) {
			tmp := img(name) + ".local"
			if err := archive.extractFile(name, tmp); err != nil {
				return nil, err
			}
			im, err := openImage(tmp)
			os.Remove(tmp)
			return im, err
		}
		r, size, err := archive.section(name)
		if err != nil {
			return nil, err
		}
		return openImageSource(img(name), r, size)
	}, nil
}

func mkdirInRoot(root, dir string) error {
	rel, err := filepath.Rel(root, dir)
	if err != nil {
		return err
	}
	r, err := os.OpenRoot(root)
	if err != nil {
		return err
	}
	defer r.Close()
	return r.MkdirAll(rel, 0o755)
}

func install(args []string) error {
	fl := flag.NewFlagSet("install", flag.ExitOnError)
	firmware := fl.String("firmware", "", "directory of the downloaded members")
	root := fl.String("root", "", "the root to make")
	ikernel := fl.String("ikernel", "", "ikernel, which runs the firmware's newfs_apfs for the disk")
	local := fl.Bool("local-ipsw", false, "read a seekable IPSW on stdin or a passed descriptor")
	socket := fl.String("local-ipsw-socket", "", "private Unix socket for IPSW descriptor")
	keep := fl.Bool("keep", false, "keep the images afterwards")
	device := fl.String("device", phoneDevice, "the device the firmware is for")
	version := fl.String("version", "", "an older system of the device's (iPhone14,7: 18.6.2)")
	host := optionFlags(fl)
	fl.Parse(args)
	if *firmware == "" || *root == "" || *ikernel == "" || fl.NArg() != 0 {
		usage()
	}
	key := *device
	if *version != "" {
		key += "@" + *version
	}
	fw, ok := firmwares[key]
	if !ok {
		return fmt.Errorf("no firmware known for %s", key)
	}
	img := func(name string) string { return filepath.Join(*firmware, name) }
	open := func(name string) (*image, error) { return openImage(img(name)) }
	treePath := img(fw.deviceTree)
	if *local {
		treePath += ".local"
		defer os.Remove(treePath)
		var err error
		if err := os.MkdirAll(*firmware, 0700); err != nil {
			return err
		}
		source := os.Stdin
		if *socket != "" {
			source, err = receiveFirmwareFD(*socket)
			if err != nil {
				return err
			}
			defer source.Close()
		}
		if fw.ota != "" {
			open = func(name string) (*image, error) {
				info, err := source.Stat()
				if err != nil {
					return nil, err
				}
				if info.Size() != fw.otaSize {
					return nil, fmt.Errorf("the selected file is not the %s update", *device)
				}
				return openImageSource(img(name), source, info.Size())
			}
		} else if open, err = openLocal(source, fw, img, treePath); err != nil {
			return err
		}
	}
	if err := os.RemoveAll(*root); err != nil {
		return err
	}

	var current string
	var started time.Time
	step := func(name string) {
		if current != "" {
			fmt.Fprintf(os.Stderr, "fwprep: %s took %s\n", current, time.Since(started).Round(time.Millisecond))
		}
		current, started = name, time.Now()
		fmt.Println("step", name)
	}

	step("system")
	systemImage := fw.systemImage
	if fw.ota != "" {
		systemImage = fw.ota
	}
	im, err := open(systemImage)
	if err != nil {
		return err
	}
	systemCache := ""
	if fw.cryptexImage == "" {
		systemCache = iosCacheDir
	}
	if fw.ota != "" {
		err = extractOTA(im, fw.deviceTree, treePath, *root, otaInstallOptions(*root, *host), progressBytes)
	} else {
		err = extract(im, "", *root, installOptions(*root, true, systemCache, *host), progressBytes)
	}
	im.Close()
	if err != nil {
		return fmt.Errorf("system volume: %w", err)
	}

	cacheDir := filepath.Join(*root, systemCache)
	if fw.cryptexImage != "" {
		step("cryptex")
		im, err = open(fw.cryptexImage)
		if err != nil {
			return err
		}
		cryptexRoot := filepath.Join(*root, "private/preboot/Cryptexes/OS")
		cryptexCache := iosCacheDir
		if *device == macDevice {
			cryptexRoot = filepath.Join(*root, "System/Volumes/Preboot/Cryptexes/OS")
			cryptexCache = macCacheDir
		}
		if err = mkdirInRoot(*root, cryptexRoot); err == nil {
			err = extract(im, "", cryptexRoot, installOptions(cryptexRoot, false, cryptexCache, *host), progressBytes)
		}
		im.Close()
		if err != nil {
			return fmt.Errorf("OS cryptex: %w", err)
		}
		cacheDir = filepath.Join(cryptexRoot, cryptexCache)
		if *device == macDevice {
			linkDir := filepath.Join(*root, "System/Cryptexes")
			if err := mkdirInRoot(*root, linkDir); err != nil {
				return err
			}
			link := filepath.Join(linkDir, "OS")
			if _, lerr := os.Lstat(link); os.IsNotExist(lerr) {
				if err := os.Symlink("../Volumes/Preboot/Cryptexes/OS", link); err != nil {
					return err
				}
			}
		}
		if fw.appCryptexImage != "" {
			im, err = open(fw.appCryptexImage)
			if err != nil {
				return err
			}
			appCryptexRoot := filepath.Join(*root, "private/preboot/Cryptexes/App")
			if *device == macDevice {
				appCryptexRoot = filepath.Join(*root, "System/Volumes/Preboot/Cryptexes/App")
			}
			if err = mkdirInRoot(*root, appCryptexRoot); err == nil {
				err = extract(im, "", appCryptexRoot, extractOptions{}, nil)
			}
			im.Close()
			if err != nil {
				return fmt.Errorf("App cryptex: %w", err)
			}
			if *device == macDevice {
				if err := ensureMacApplicationsLinks(*root); err != nil {
					return err
				}
			}
		}
	}

	step("cache")
	if *device == visionDevice {
		if err := checkVisionRoot(*root); err != nil {
			return err
		}
		dt, _, err := readDeviceTree(treePath)
		if err != nil {
			return fmt.Errorf("visionOS device tree: %w", err)
		}
		if m, _ := dt.prop("model"); cstr(m) != visionDevice {
			return fmt.Errorf("visionOS: unexpected device tree model %q", cstr(m))
		}
	}
	if err := patchCache(cacheDir); err != nil {
		return fmt.Errorf("shared cache: %w", err)
	}
	if host.NoLse {
		if err := rewriteLse(cacheDir); err != nil {
			return fmt.Errorf("shared cache: %w", err)
		}
	}

	step("registry")
	if _, err := ensureDeviceIdentity(*root); err != nil {
		return fmt.Errorf("device identity: %w", err)
	}
	if err := installRegistry(*root, treePath); err != nil {
		return fmt.Errorf("registry: %w", err)
	}

	step("data")
	if *device == macDevice {
		if err := prepareMacOSData(*root); err != nil {
			return fmt.Errorf("macOS data volume: %w", err)
		}
	} else {
		if err := prepareData(*root, *ikernel, false, "no"); err != nil {
			return fmt.Errorf("data volume: %w", err)
		}
	}

	for _, f := range []string{".system-volume", "private/var/.data-volume"} {
		if err := os.WriteFile(filepath.Join(*root, f), nil, 0o644); err != nil {
			return err
		}
	}
	if err := syncRoot(*root); err != nil {
		return err
	}
	if !*keep && !*local {
		for _, name := range []string{fw.systemImage, fw.cryptexImage, fw.appCryptexImage, fw.ota} {
			if name == "" {
				continue
			}
			os.Remove(img(name))
			os.Remove(img(name) + ".key")
		}
	}
	step("done")
	return nil
}

func progressBytes(files, bytes int64) { fmt.Printf("progress %d %d\n", bytes, files) }

func writePlist(path string, v any) error {
	b, err := plist.Marshal(v, plist.BinaryFormat)
	if err != nil {
		return err
	}
	return os.WriteFile(path, b, 0o644)
}

func lastLines(b []byte, n int) string {
	lines := bytes.Split(bytes.TrimSpace(b), []byte("\n"))
	if len(lines) > n {
		lines = lines[len(lines)-n:]
	}
	return string(bytes.Join(lines, []byte("\n")))
}
