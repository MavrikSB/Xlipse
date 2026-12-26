// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"compress/zlib"
	"encoding/binary"
	"errors"
	"fmt"
	"io"

	"github.com/blacktop/lzfse-cgo"
)

const (
	decmpfsMagic     = 0x636d7066
	decmpfsChunk     = 65536
	decmpfsMaxInline = 64 << 20
	decmpfsMaxSize   = 1 << 40
)

func decmpfsHeader(attr []byte) (kind uint32, size uint64, err error) {
	if len(attr) < 16 || binary.LittleEndian.Uint32(attr) != decmpfsMagic {
		return 0, 0, errors.New("bad com.apple.decmpfs attribute")
	}
	kind, size = binary.LittleEndian.Uint32(attr[4:]), binary.LittleEndian.Uint64(attr[8:])
	if size > decmpfsMaxSize {
		return 0, 0, fmt.Errorf("compressed file of %d bytes", size)
	}
	return kind, size, nil
}

func decmpfsInResource(kind uint32) bool {
	return kind == 4 || kind == 8 || kind == 10 || kind == 12 || kind == 14
}

func decmpfsBlock(kind uint32, data []byte, size int) ([]byte, error) {
	if size < 0 {
		return nil, fmt.Errorf("decmpfs negative size %d", size)
	}
	if size == 0 {
		return nil, nil
	}
	if len(data) == 0 {
		return nil, io.ErrUnexpectedEOF
	}
	stored := func() ([]byte, error) {
		if len(data)-1 != size {
			return nil, fmt.Errorf("decmpfs type %d: stored chunk of %d bytes for %d", kind, len(data)-1, size)
		}
		return data[1:], nil
	}
	switch kind {
	case 1, 9, 10:
		if len(data) == size {
			return data, nil
		}
		return stored()
	case 3, 4:
		if data[0]&0x0f == 0x0f {
			return stored()
		}
		zr, err := zlib.NewReader(bytes.NewReader(data))
		if err != nil {
			return nil, fmt.Errorf("decmpfs zlib: %w", err)
		}
		defer zr.Close()
		out := make([]byte, size)
		if _, err := io.ReadFull(zr, out); err != nil {
			return nil, fmt.Errorf("decmpfs zlib: %w", err)
		}
		var extra [1]byte
		if n, err := zr.Read(extra[:]); n != 0 || err != io.EOF {
			if err != nil && err != io.EOF {
				return nil, fmt.Errorf("decmpfs zlib: %w", err)
			}
			return nil, errors.New("decmpfs zlib: trailing decompressed data")
		}
		return out, nil
	case 7, 8:
		if data[0] == 0x06 {
			return stored()
		}
		out := make([]byte, size+1)
		if n := lzfse.DecodeLZVNBuffer(data, out); n != uint(size) {
			return nil, fmt.Errorf("decmpfs LZVN: %d bytes for %d", n, size)
		}
		return out[:size], nil
	case 11, 12:
		if data[0] != 'b' {
			return stored()
		}
		out := make([]byte, size+1)
		if n := lzfse.DecodeBufferInto(data, out); n != size {
			return nil, fmt.Errorf("decmpfs LZFSE: %d bytes for %d", n, size)
		}
		return out[:size], nil
	case 13, 14:
		if data[0] == 0xff {
			return stored()
		}
		out := make([]byte, size)
		if status, n := lzfse.LzBitMapDecompressLen(data, out); status != 0 || n != size {
			return nil, fmt.Errorf("decmpfs LZBITMAP: status %d, %d bytes for %d", status, n, size)
		}
		return out, nil
	}
	return nil, fmt.Errorf("decmpfs compression type %d not supported", kind)
}

func decmpfsChunks(kind uint32, rsrc io.ReaderAt, rsrcSize int64, size uint64) ([][2]int64, error) {
	if rsrcSize < 0 {
		return nil, errors.New("negative decmpfs resource fork size")
	}
	if size == 0 {
		return nil, nil
	}
	count := int64((size + decmpfsChunk - 1) / decmpfsChunk)
	if kind == 4 {
		var head [16]byte
		if rn, err := rsrc.ReadAt(head[:], 0); rn != len(head) || (err != nil && err != io.EOF) {
			if err == nil || err == io.EOF {
				err = io.ErrUnexpectedEOF
			}
			return nil, err
		}
		dataAt := int64(binary.BigEndian.Uint32(head[0:]))
		dataLen := int64(binary.BigEndian.Uint32(head[8:]))
		if dataAt < 16 || dataAt > rsrcSize || dataLen > rsrcSize-dataAt || dataLen < 8 || (dataLen-8)/8 < count {
			return nil, errors.New("bad zlib resource fork")
		}
		tableLen := int64(8 + 8*count)
		table := make([]byte, tableLen)
		if rn, err := rsrc.ReadAt(table, dataAt); rn != len(table) || (err != nil && err != io.EOF) {
			if err == nil || err == io.EOF {
				err = io.ErrUnexpectedEOF
			}
			return nil, err
		}
		if int64(binary.LittleEndian.Uint32(table[4:])) != count {
			return nil, errors.New("zlib resource fork with the wrong chunk count")
		}
		chunks := make([][2]int64, count)
		dataEnd := dataAt + dataLen
		for i := range chunks {
			off := int64(binary.LittleEndian.Uint32(table[8+8*i:]))
			n := int64(binary.LittleEndian.Uint32(table[12+8*i:]))
			if off > dataLen-4 {
				return nil, fmt.Errorf("bad zlib resource chunk %d", i)
			}
			at := dataAt + 4 + off
			if at < dataAt+tableLen || n == 0 || n > 2*decmpfsChunk || n > dataEnd-at {
				return nil, fmt.Errorf("bad zlib resource chunk %d", i)
			}
			chunks[i] = [2]int64{at, n}
		}
		return chunks, nil
	}
	if rsrcSize < 4 || count > (rsrcSize-4)/4 {
		return nil, errors.New("decmpfs resource fork shorter than its table")
	}
	table := make([]byte, 4*(count+1))
	if rn, err := rsrc.ReadAt(table, 0); rn != len(table) || (err != nil && err != io.EOF) {
		if err == nil || err == io.EOF {
			err = io.ErrUnexpectedEOF
		}
		return nil, err
	}
	chunks := make([][2]int64, count)
	for i := range chunks {
		start := int64(binary.LittleEndian.Uint32(table[4*i:]))
		end := int64(binary.LittleEndian.Uint32(table[4*i+4:]))
		if start < int64(len(table)) || end <= start || end-start > 2*decmpfsChunk || end > rsrcSize {
			return nil, fmt.Errorf("bad resource chunk %d", i)
		}
		chunks[i] = [2]int64{start, end - start}
	}
	return chunks, nil
}

func decmpfsWrite(w io.Writer, attr []byte, rsrc io.ReaderAt, rsrcSize int64) error {
	kind, size, err := decmpfsHeader(attr)
	if err != nil {
		return err
	}
	if !decmpfsInResource(kind) {
		if size > decmpfsMaxInline {
			return fmt.Errorf("decmpfs attribute of %d bytes", size)
		}
		out, err := decmpfsBlock(kind, attr[16:], int(size))
		if err != nil {
			return err
		}
		_, err = w.Write(out)
		return err
	}
	if size == 0 {
		return nil
	}
	if rsrc == nil {
		return errors.New("compressed file without its resource fork")
	}
	chunks, err := decmpfsChunks(kind, rsrc, rsrcSize, size)
	if err != nil {
		return err
	}
	buf := make([]byte, 2*decmpfsChunk)
	for i, c := range chunks {
		in := buf[:c[1]]
		if rn, err := rsrc.ReadAt(in, c[0]); rn != len(in) || (err != nil && err != io.EOF) {
			if err == nil || err == io.EOF {
				err = io.ErrUnexpectedEOF
			}
			return err
		}
		n := int(min(int64(decmpfsChunk), int64(size)-int64(i)*decmpfsChunk))
		out, err := decmpfsBlock(kind, in, n)
		if err != nil {
			return fmt.Errorf("chunk %d: %w", i, err)
		}
		if _, err := w.Write(out); err != nil {
			return err
		}
	}
	return nil
}
