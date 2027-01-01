// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bufio"
	"encoding/binary"
	"fmt"
	"io"
	"math"
	"sync"

	"idroid/tools/fwprep/lzraven"
)

type aaBlob struct {
	key  string
	size uint64
}

type aaEntry struct {
	typ     byte
	op      byte
	path    string
	link    string
	label   string
	mode    uint32
	hasMode bool
	blobs   []aaBlob
}

func (e *aaEntry) size(key string) uint64 {
	for _, b := range e.blobs {
		if b.key == key {
			return b.size
		}
	}
	return 0
}

type aaReader struct {
	r       *bufio.Reader
	entry   *aaEntry
	next    int
	left    uint64
	scratch []byte
}

func newAAReader(r io.Reader) *aaReader {
	return &aaReader{r: bufio.NewReaderSize(r, 1<<20)}
}

func (a *aaReader) Next() (*aaEntry, error) {
	if err := a.skipBlobs(); err != nil {
		return nil, err
	}
	var head [6]byte
	if _, err := io.ReadFull(a.r, head[:]); err != nil {
		if err == io.ErrUnexpectedEOF {
			return nil, fmt.Errorf("archive: truncated header")
		}
		return nil, err
	}
	if m := string(head[:4]); m != "AA01" && m != "YAA1" {
		return nil, fmt.Errorf("archive: bad magic %q", m)
	}
	size := int(binary.LittleEndian.Uint16(head[4:]))
	if size < 6 {
		return nil, fmt.Errorf("archive: header size %d", size)
	}
	if cap(a.scratch) < size-6 {
		a.scratch = make([]byte, size-6)
	}
	h := a.scratch[:size-6]
	if _, err := io.ReadFull(a.r, h); err != nil {
		return nil, fmt.Errorf("archive: truncated header: %w", err)
	}
	e, err := parseAAHeader(h)
	if err != nil {
		return nil, err
	}
	a.entry, a.next, a.left = e, 0, 0
	if len(e.blobs) > 0 {
		a.left = e.blobs[0].size
	}
	return e, nil
}

func parseAAHeader(h []byte) (*aaEntry, error) {
	e := &aaEntry{}
	uint := func(b []byte) uint64 {
		var v uint64
		for i := len(b) - 1; i >= 0; i-- {
			v = v<<8 | uint64(b[i])
		}
		return v
	}
	for len(h) > 0 {
		if len(h) < 4 {
			return nil, fmt.Errorf("archive: truncated field")
		}
		key, kind := string(h[:3]), h[3]
		h = h[4:]
		var n int
		switch kind {
		case '*':
		case '1', '2', '4', '8':
			n = int(kind - '0')
		case 'P':
			if len(h) < 2 {
				return nil, fmt.Errorf("archive: truncated %s", key)
			}
			l := int(binary.LittleEndian.Uint16(h))
			if len(h) < 2+l {
				return nil, fmt.Errorf("archive: truncated %s", key)
			}
			s := string(h[2 : 2+l])
			switch key {
			case "PAT":
				e.path = s
			case "LNK":
				e.link = s
			case "LBL":
				e.label = s
			}
			h = h[2+l:]
			continue
		case 'A', 'B', 'C':
			n = map[byte]int{'A': 2, 'B': 4, 'C': 8}[kind]
			if len(h) < n {
				return nil, fmt.Errorf("archive: truncated %s", key)
			}
			e.blobs = append(e.blobs, aaBlob{key, uint(h[:n])})
		case 'S':
			n = 8
		case 'T':
			n = 12
		case 'F':
			n = 4
		case 'G':
			n = 20
		case 'H':
			n = 32
		case 'I':
			n = 48
		case 'J':
			n = 64
		default:
			return nil, fmt.Errorf("archive: field %s of unknown type %q", key, kind)
		}
		if len(h) < n {
			return nil, fmt.Errorf("archive: truncated %s", key)
		}
		if kind >= '1' && kind <= '8' {
			v := uint(h[:n])
			switch key {
			case "TYP":
				if v > math.MaxUint8 {
					return nil, fmt.Errorf("archive: TYP value %d out of range", v)
				}
				e.typ = byte(v)
			case "YOP":
				if v > math.MaxUint8 {
					return nil, fmt.Errorf("archive: YOP value %d out of range", v)
				}
				e.op = byte(v)
			case "MOD":
				if v > math.MaxUint32 {
					return nil, fmt.Errorf("archive: MOD value %d out of range", v)
				}
				e.mode, e.hasMode = uint32(v), true
			}
		}
		h = h[n:]
	}
	return e, nil
}

func (a *aaReader) Blob(key string) (io.Reader, uint64, error) {
	e := a.entry
	if e == nil {
		return nil, 0, fmt.Errorf("archive: no current entry")
	}
	for ; a.next < len(e.blobs); a.next++ {
		if e.blobs[a.next].key == key {
			b := &aaBlobReader{a: a, entry: e}
			return b, a.left, nil
		}
		left, err := discardExact(a.r, a.left)
		a.left = left
		if err != nil {
			return nil, 0, fmt.Errorf("archive: %s: %w", e.path, err)
		}
		if a.next+1 < len(e.blobs) {
			a.left = e.blobs[a.next+1].size
		}
	}
	return nil, 0, fmt.Errorf("archive: %s has no %s", e.path, key)
}

type aaBlobReader struct {
	a     *aaReader
	entry *aaEntry
}

func (b *aaBlobReader) Read(p []byte) (int, error) {
	a := b.a
	if a.entry != b.entry {
		return 0, fmt.Errorf("archive: stale blob reader")
	}
	if a.left == 0 {
		return 0, io.EOF
	}
	if uint64(len(p)) > a.left {
		p = p[:a.left]
	}
	n, err := a.r.Read(p)
	a.left -= uint64(n)
	if err == io.EOF && a.left > 0 {
		err = io.ErrUnexpectedEOF
	}
	return n, err
}

func (a *aaReader) skipBlobs() error {
	e := a.entry
	if e == nil {
		return nil
	}
	for ; a.next < len(e.blobs); a.next++ {
		left, err := discardExact(a.r, a.left)
		a.left = left
		if err != nil {
			return fmt.Errorf("archive: %s: %w", e.path, err)
		}
		if a.next+1 < len(e.blobs) {
			a.left = e.blobs[a.next+1].size
		}
	}
	a.entry, a.left = nil, 0
	return nil
}

func discardExact(r io.Reader, n uint64) (uint64, error) {
	for n > 0 {
		chunk := int64(math.MaxInt64)
		if n < uint64(chunk) {
			chunk = int64(n)
		}
		got, err := io.CopyN(io.Discard, r, chunk)
		n -= uint64(got)
		if err != nil {
			return n, err
		}
	}
	return 0, nil
}

type blockDecoder func(algo byte, dst, src []byte) error

func decodeBlock(algo byte, dst, src []byte) error {
	if algo != 'm' {
		return fmt.Errorf("no decoder for this compression")
	}
	n, err := lzraven.Decode(dst, src)
	if err == nil && n != len(dst) {
		err = fmt.Errorf("%d bytes of %d", n, len(dst))
	}
	return err
}

const maxPBZBlock = 64 << 20

type pbzReader struct {
	blocks chan chan pbzBlock
	held   chan struct{}
	stop   chan struct{}
	wg     sync.WaitGroup
	last   bool
	cur    []byte
	err    error
}

type pbzBlock struct {
	data []byte
	err  error
}

func newPBZReader(r io.Reader, decode blockDecoder, atOnce int) (*pbzReader, error) {
	if atOnce < 1 {
		return nil, fmt.Errorf("pbz: invalid concurrency %d", atOnce)
	}
	var head [12]byte
	if _, err := io.ReadFull(r, head[:]); err != nil {
		return nil, fmt.Errorf("pbz: %w", err)
	}
	if string(head[:3]) != "pbz" {
		return nil, fmt.Errorf("pbz: bad magic %q", head[:4])
	}
	p := &pbzReader{
		blocks: make(chan chan pbzBlock, atOnce),
		held:   make(chan struct{}, atOnce),
		stop:   make(chan struct{}),
	}
	go func() {
		defer close(p.blocks)
		for {
			select {
			case p.held <- struct{}{}:
			case <-p.stop:
				return
			}
			out := make(chan pbzBlock, 1)
			src, size, err := nextPBZBlock(r)
			if err == io.EOF {
				return
			}
			p.blocks <- out
			if err != nil {
				out <- pbzBlock{err: fmt.Errorf("pbz: %w", err)}
				return
			}
			if len(src) == size {
				out <- pbzBlock{data: src}
				continue
			}
			p.wg.Go(func() {
				dst := make([]byte, size)
				err := decode(head[3], dst, src)
				if err != nil {
					err = fmt.Errorf("pbz%c: %w", head[3], err)
				}
				out <- pbzBlock{dst, err}
			})
		}
	}()
	return p, nil
}

func nextPBZBlock(r io.Reader) ([]byte, int, error) {
	var head [16]byte
	if _, err := io.ReadFull(r, head[:]); err != nil {
		return nil, 0, err
	}
	size, stored := binary.BigEndian.Uint64(head[:8]), binary.BigEndian.Uint64(head[8:])
	if size > maxPBZBlock || stored > maxPBZBlock {
		return nil, 0, fmt.Errorf("block of %d bytes (%d stored)", size, stored)
	}
	src := make([]byte, stored)
	if _, err := io.ReadFull(r, src); err != nil {
		if err == io.EOF {
			err = io.ErrUnexpectedEOF
		}
		return nil, 0, err
	}
	return src, int(size), nil
}

func (p *pbzReader) Read(b []byte) (int, error) {
	for len(p.cur) == 0 {
		if p.err != nil {
			return 0, p.err
		}
		if p.last {
			p.last, p.cur = false, nil
			<-p.held
		}
		next, ok := <-p.blocks
		if !ok {
			p.err = io.EOF
			continue
		}
		block := <-next
		p.last, p.cur, p.err = true, block.data, block.err
		if block.err != nil {
			p.cur = nil
		}
	}
	n := copy(b, p.cur)
	p.cur = p.cur[n:]
	return n, nil
}

func (p *pbzReader) Close() {
	close(p.stop)
	for range p.blocks {
	}
	p.wg.Wait()
}
