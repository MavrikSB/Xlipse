// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"fmt"
	"io"
	"io/fs"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"sync"
	"sync/atomic"

	apfs "github.com/blacktop/go-apfs"
	"github.com/blacktop/go-apfs/types"

	"idroid/tools/fwprep/aea"
)

type image struct {
	path   string
	file   *os.File
	source io.ReaderAt
	size   int64
}

var workers = runtime.NumCPU()

func openImage(path string) (*image, error) {
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	info, err := f.Stat()
	if err != nil {
		f.Close()
		return nil, err
	}
	img, err := openImageSource(path, f, info.Size())
	if err != nil {
		f.Close()
		return nil, err
	}
	img.file = f
	return img, nil
}

func openImageSource(path string, source io.ReaderAt, size int64) (*image, error) {
	img := &image{path: path, source: source, size: size}
	magic := make([]byte, 4)
	if _, err := source.ReadAt(magic, 0); err == nil && string(magic) == "AEA1" {
		key, err := archiveKey(source, size, path+".key")
		if err != nil {
			return nil, err
		}
		r, err := aea.NewReader(source, size, key, (workers*8+32)<<20)
		if err != nil {
			return nil, fmt.Errorf("%s: %w", path, err)
		}
		img.source, img.size = r, r.Size()
	}
	return img, nil
}

func (img *image) reader() (*apfs.Reader, error) {
	r, err := apfs.OpenReader(img.source, img.size)
	if err != nil {
		return nil, fmt.Errorf("%s: %w", img.path, err)
	}
	return r, nil
}

func (img *image) Close() error {
	if img.file != nil {
		return img.file.Close()
	}
	return nil
}

func archiveKey(f io.ReaderAt, size int64, keyFile string) ([]byte, error) {
	md, err := aea.ReadMetadata(f, size)
	if err != nil {
		return nil, err
	}
	if pem, err := os.ReadFile(keyFile); err == nil && len(pem) > 0 {
		if key, err := md.SymmetricKey(pem); err == nil {
			return key, nil
		}
	}
	keys, err := md.GetPrivateKey(nil)
	if err != nil {
		return nil, err
	}
	for _, pem := range keys {
		key, err := md.SymmetricKey(pem)
		if err != nil {
			return nil, err
		}
		os.WriteFile(keyFile, pem, 0o600)
		return key, nil
	}
	return nil, fmt.Errorf("no private key for the archive")
}

func ls(args []string) error {
	if len(args) < 1 {
		usage()
	}
	img, err := openImage(args[0])
	if err != nil {
		return err
	}
	defer img.Close()
	r, err := img.reader()
	if err != nil {
		return err
	}
	path := ""
	if len(args) > 1 {
		path = args[1]
	}
	dir, err := r.Lookup(path)
	if err != nil {
		return err
	}
	entries, err := r.ReadDirID(dir.ID)
	if err != nil {
		return err
	}
	for _, e := range entries {
		f, err := r.OpenFileID(e.ID)
		if err != nil {
			fmt.Printf("?          %12s %s (%v)\n", "", e.Name, err)
			continue
		}
		fmt.Printf("%-11v %12d %s\n", f.Mode, f.Size, e.Name)
	}
	return nil
}

type fileJob struct {
	id        uint64
	path, rel string
}

type extractor struct {
	img   *image
	skip  func(rel string) bool
	jobs  chan fileJob
	first map[uint64]string
	links [][2]string
	dirs  []dirMode
	files atomic.Int64
	bytes atomic.Int64
}

type dirMode struct {
	path string
	mode fs.FileMode
}

func extract(img *image, from, dest string, skip func(string) bool, progress func(files, bytes int64)) error {
	walker, err := img.reader()
	if err != nil {
		return err
	}
	top, err := walker.Lookup(from)
	if err != nil {
		return err
	}
	if err := os.MkdirAll(dest, 0o755); err != nil {
		return err
	}
	e := &extractor{img: img, skip: skip, jobs: make(chan fileJob, 4096), first: map[uint64]string{}}
	done := make(chan struct{})
	if progress != nil {
		go func() {
			for {
				select {
				case <-done:
					return
				case <-tick():
					progress(e.files.Load(), e.bytes.Load())
				}
			}
		}()
	}

	var wg sync.WaitGroup
	var failOnce sync.Once
	var failure error
	stop := make(chan struct{})
	fail := func(err error) {
		failOnce.Do(func() {
			failure = err
			close(stop)
		})
	}
	for i := 0; i < workers; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			r, err := img.reader()
			if err != nil {
				fail(err)
				return
			}
			buf := make([]byte, 1<<20)
			for job := range e.jobs {
				select {
				case <-stop:
					continue
				default:
				}
				if err := e.file(r, buf, job); err != nil {
					fail(err)
				}
			}
		}()
	}
	walkErr := e.dir(walker, top.ID, dest, "", stop)
	close(e.jobs)
	wg.Wait()
	if walkErr != nil && failure == nil {
		failure = walkErr
	}
	if failure == nil {
		failure = e.finish()
	}
	close(done)
	if progress != nil {
		progress(e.files.Load(), e.bytes.Load())
	}
	return failure
}

func (e *extractor) dir(r *apfs.Reader, id uint64, dest, rel string, stop <-chan struct{}) error {
	select {
	case <-stop:
		return nil
	default:
	}
	entries, err := r.ReadDirID(id)
	if err != nil {
		return fmt.Errorf("%s: %w", rel, err)
	}
	for _, ent := range entries {
		childRel := ent.Name
		if rel != "" {
			childRel = rel + "/" + ent.Name
		}
		if e.skip != nil && e.skip(childRel) {
			continue
		}
		if strings.ContainsAny(ent.Name, "/\x00") || ent.Name == "." || ent.Name == ".." {
			return fmt.Errorf("unsafe name %q in %s", ent.Name, rel)
		}
		path := filepath.Join(dest, ent.Name)
		switch ent.Type {
		case uint16(types.DT_DIR):
			f, err := r.OpenFileID(ent.ID)
			if err != nil {
				return fmt.Errorf("%s: %w", childRel, err)
			}
			if err := os.Mkdir(path, 0o755); err != nil && !os.IsExist(err) {
				return err
			}
			e.dirs = append(e.dirs, dirMode{path, unixMode(f.Mode) | 0o700})
			if err := e.dir(r, ent.ID, path, childRel, stop); err != nil {
				return err
			}
		case uint16(types.DT_LNK):
			target, err := r.Readlink(ent.ID)
			if err != nil {
				return fmt.Errorf("%s: %w", childRel, err)
			}
			os.Remove(path)
			if err := os.Symlink(target, path); err != nil {
				return err
			}
		case uint16(types.DT_REG):
			if first, ok := e.first[ent.ID]; ok {
				e.links = append(e.links, [2]string{first, path})
				continue
			}
			e.first[ent.ID] = path
			select {
			case e.jobs <- fileJob{ent.ID, path, childRel}:
			case <-stop:
				return nil
			}
		default:
		}
	}
	return nil
}

func (e *extractor) file(r *apfs.Reader, buf []byte, job fileJob) error {
	f, err := r.OpenFileID(job.id)
	if err != nil {
		return fmt.Errorf("%s: %w", job.rel, err)
	}
	out, err := os.OpenFile(job.path, os.O_WRONLY|os.O_CREATE|os.O_TRUNC, 0o600)
	if err != nil {
		return err
	}
	for off := int64(0); off < f.Size; {
		n := min(int64(len(buf)), f.Size-off)
		if _, err := f.ReadAt(buf[:n], off); err != nil && err != io.EOF {
			out.Close()
			return fmt.Errorf("%s: %w", job.rel, err)
		}
		if _, err := out.Write(buf[:n]); err != nil {
			out.Close()
			return err
		}
		off += n
		e.bytes.Add(n)
	}
	if err := out.Close(); err != nil {
		return err
	}
	if err := os.Chmod(job.path, unixMode(f.Mode)|0o600); err != nil {
		return err
	}
	e.files.Add(1)
	return nil
}

func (e *extractor) finish() error {
	for _, l := range e.links {
		os.Remove(l[1])
		if err := os.Link(l[0], l[1]); err != nil {
			if err := copyFile(l[0], l[1]); err != nil {
				return err
			}
		}
	}
	for i := len(e.dirs) - 1; i >= 0; i-- {
		if err := os.Chmod(e.dirs[i].path, e.dirs[i].mode); err != nil {
			return err
		}
	}
	return nil
}

func unixMode(m fs.FileMode) fs.FileMode {
	return m.Perm() | (m & fs.ModeSticky)
}

func extractCmd(args []string) error {
	if len(args) < 2 {
		usage()
	}
	img, err := openImage(args[0])
	if err != nil {
		return err
	}
	defer img.Close()
	from := ""
	if len(args) > 2 {
		from = args[2]
	}
	return extract(img, from, args[1], nil, func(files, bytes int64) {
		fmt.Printf("progress %d files %d bytes\n", files, bytes)
	})
}

func decryptCmd(args []string) error {
	if len(args) != 2 {
		usage()
	}
	f, err := os.Open(args[0])
	if err != nil {
		return err
	}
	info, err := f.Stat()
	if err != nil {
		return err
	}
	key, err := archiveKey(f, info.Size(), args[0]+".key")
	f.Close()
	if err != nil {
		return err
	}
	return aea.Decrypt(args[0], args[1], key)
}

func copyFile(from, to string) error {
	in, err := os.Open(from)
	if err != nil {
		return err
	}
	defer in.Close()
	info, err := in.Stat()
	if err != nil {
		return err
	}
	out, err := os.OpenFile(to, os.O_WRONLY|os.O_CREATE|os.O_TRUNC, info.Mode().Perm()|0o600)
	if err != nil {
		return err
	}
	if _, err := io.Copy(out, in); err != nil {
		out.Close()
		return err
	}
	if err := out.Close(); err != nil {
		return err
	}
	return os.Chmod(to, info.Mode().Perm())
}
