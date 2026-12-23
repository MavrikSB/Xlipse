// SPDX-License-Identifier: GPL-3.0-or-later
package aea

import (
	"context"
	"fmt"
	"io"
	"sync"
	"sync/atomic"

	"github.com/hashicorp/golang-lru/v2/simplelru"
)

type Reader struct {
	source   io.ReaderAt
	root     RootHeader
	segments []decryptSegment

	mu       sync.Mutex
	cache    *simplelru.LRU[int, *pending]
	capacity int
	inflight map[int]*pending
	decoders sync.Pool
}

type pending struct {
	done    chan struct{}
	data    []byte
	err     error
	readers atomic.Int32
}

func (r *Reader) Size() int64 { return int64(r.root.FileSize) }

const maxIndexedSegments = 1 << 20

func NewReader(source io.ReaderAt, size int64, key []byte, cacheBytes int) (*Reader, error) {
	mainKey, root, clusterMAC, offset, err := readPrologue(source, size, key)
	if err != nil {
		return nil, err
	}
	checksumBytes, err := validateRoot(root, size)
	if err != nil {
		return nil, err
	}
	if (root.FileSize+uint64(root.SegmentSize)-1)/uint64(root.SegmentSize) > maxIndexedSegments {
		return nil, fmt.Errorf("AEA segment index exceeds limit")
	}
	if cacheBytes <= 0 {
		cacheBytes = decryptMemoryBudget
	}
	r := &Reader{source: source, root: root, inflight: map[int]*pending{}}
	r.decoders.New = func() any { return new(segmentDecoder) }
	r.capacity = max(1, cacheBytes/int(root.SegmentSize))
	r.cache, err = simplelru.NewLRU[int, *pending](r.capacity, nil)
	if err != nil {
		return nil, err
	}
	_, _, err = walkSegments(context.Background(), source, offset, size, mainKey, clusterMAC, root, checksumBytes, func(job decryptSegment) error {
		r.segments = append(r.segments, job)
		return nil
	})
	if err != nil {
		return nil, err
	}
	return r, nil
}

func (r *Reader) segment(index int) *pending {
	r.mu.Lock()
	if p, ok := r.cache.Get(index); ok {
		p.readers.Add(1)
		r.mu.Unlock()
		return p
	}
	if p, ok := r.inflight[index]; ok {
		p.readers.Add(1)
		r.mu.Unlock()
		<-p.done
		return p
	}
	p := &pending{done: make(chan struct{})}
	p.readers.Store(1)
	r.inflight[index] = p
	r.mu.Unlock()

	d := r.decoders.Get().(*segmentDecoder)
	job := r.segments[index]
	p.data, p.err = d.decrypt(r.source, job, r.root.Compression, r.root.Checksum)

	r.mu.Lock()
	if p.err == nil {
		var spare []byte
		if r.cache.Len() == r.capacity {
			_, old, _ := r.cache.RemoveOldest()
			if old.readers.Load() == 0 {
				spare = old.data
			}
		}
		if job.header.CompressedSize == job.header.DecompressedSize {
			d.data = spare
		} else {
			d.decoded = spare
		}
		r.cache.Add(index, p)
	}
	delete(r.inflight, index)
	r.mu.Unlock()
	close(p.done)
	r.decoders.Put(d)
	return p
}

func (r *Reader) ReadAt(p []byte, off int64) (int, error) {
	if off < 0 {
		return 0, fmt.Errorf("negative AEA offset")
	}
	n := 0
	for n < len(p) && off < r.Size() {
		index := int(off / int64(r.root.SegmentSize))
		part := r.segment(index)
		if part.err != nil {
			part.readers.Add(-1)
			return n, part.err
		}
		count := copy(p[n:], part.data[off-r.segments[index].output:])
		part.readers.Add(-1)
		n += count
		off += int64(count)
	}
	if n < len(p) {
		return n, io.EOF
	}
	return n, nil
}
