// SPDX-License-Identifier: GPL-2.0-or-later

package lzraven

import (
	"encoding/binary"
	"errors"
	"fmt"
)

const (
	magic = 0xecca002b

	flagStored = 1 << 0
	flagARM64  = 1 << 1
	flagX86    = 1 << 2

	minCoded = 64
	maxCoded = 512 << 10
	tailLen  = 32
)

var ErrCorrupt = errors.New("lzraven: corrupt stream")

var ErrTooLong = errors.New("lzraven: more data than expected")

type filtered struct {
	start, end int
	flags      uint32
}

func Decode(dst, src []byte) (int, error) {
	if len(src) < 12 || binary.LittleEndian.Uint32(src) != magic {
		return 0, fmt.Errorf("%w: no header", ErrCorrupt)
	}
	if p := binary.LittleEndian.Uint32(src[4:]); p&(1<<26-1) != 0 {
		return 0, fmt.Errorf("%w: header parameters %#x", ErrCorrupt, p)
	}
	d := decoder{out: dst, model: *freshModel}
	var filters []filtered
	for src = src[8:]; ; {
		if len(src) < 4 {
			return 0, fmt.Errorf("%w: no end", ErrCorrupt)
		}
		head := binary.LittleEndian.Uint32(src)
		src = src[4:]
		if head == 0 {
			break
		}
		size, flags := int(head>>12), head&0xfff
		if size > len(src) {
			return 0, fmt.Errorf("%w: a block is cut short", ErrCorrupt)
		}
		payload, start := src[:size], d.pos
		src = src[size:]
		if flags&flagStored != 0 {
			if len(dst)-d.pos < size {
				return 0, ErrTooLong
			}
			d.pos += copy(dst[d.pos:], payload)
		} else if err := d.block(payload); err != nil {
			return 0, fmt.Errorf("%w (block at %d)", err, start)
		}
		if flags&(flagARM64|flagX86) != 0 {
			filters = append(filters, filtered{start, d.pos, flags})
		}
	}
	for _, f := range filters {
		unfilter(dst[:f.end], f.start, f.flags)
	}
	return d.pos, nil
}

type decoder struct {
	rans  ransDecoder
	model model
	out   []byte
	pos   int
}

func (d *decoder) length(first *cdf, l *ladder, align uint) int {
	switch s := d.rans.symbol(first, 6); {
	case s < 10:
		return int(s)
	case s == 10:
		return int(10 + d.rans.symbol(&l.escape10, 6))
	case s < 14:
		return int(16*s + d.rans.symbol(&l.second[align&3], 6) - 150)
	case s == 14:
		e := d.rans.symbol(&l.escape14, 6)
		return int(16*(e+14) + d.rans.symbol(&l.second[align&3], 6) - 150)
	}
	return 330
}

func (d *decoder) block(payload []byte) error {
	r, m := &d.rans, &d.model
	if !r.start(payload) {
		return fmt.Errorf("%w: payload of %d bytes", ErrCorrupt, len(payload))
	}

	size := m.lastBlock
	if bits := uint(r.bypass(5)); bits > 24 {
		return fmt.Errorf("%w: block length", ErrCorrupt)
	} else if bits != 0 {
		v := int64(1<<bits | r.bypass(bits))
		if v&1 != 0 {
			size += v >> 1
		} else {
			size -= v >> 1
		}
	}
	if size < minCoded || size > maxCoded {
		return fmt.Errorf("%w: block of %d bytes", ErrCorrupt, size)
	}
	m.lastBlock = size
	if int64(len(d.out)-d.pos) < size {
		return ErrTooLong
	}

	blockEnd := d.pos + int(size)
	out, pos := d.out[:blockEnd-tailLen], d.pos
	if pos == 0 {
		out[0] = byte(r.bypass(8))
		pos = 1
	}
	for pos < len(out) {
		align := uint(pos) & 3
		state := m.state % states
		if !r.bit(&m.isMatch[state][align]) {
			top := out[pos-1] >> 6
			var hi, lo uint
			if depth := literalContext[state]; depth < 3 {
				if uint(m.reps[0]-1) >= uint(pos) {
					return fmt.Errorf("%w: distance %d at %d", ErrCorrupt, m.reps[0], pos)
				}
				b := uint(out[pos-m.reps[0]])
				hi = r.symbol(&m.matchedHigh[depth][top][b>>4], 6)
				if hi == b>>4 {
					lo = r.symbol(&m.matchedLow[depth][b&15], 6)
				} else {
					lo = r.symbol(&m.plainLow[top][align][hi&15], 7)
				}
			} else {
				hi = r.symbol(&m.plainHigh[top][align], 7)
				lo = r.symbol(&m.plainLow[top][align][hi&15], 7)
			}
			out[pos] = byte(hi<<4 | lo)
			pos++
			m.state = uint(afterLiteral[state])
			continue
		}

		var dist, n int
		switch c := r.symbol(&m.command[state], 6); {
		case c < 7:
			n = 2 + d.length(&m.matchFirst[c][align], &m.matchLen, align)
			hi := r.symbol(&m.distance[c][0], 7)
			lo := r.symbol(&m.distance[c][1], 7)
			if c == 0 {
				dist = int(hi<<4+lo) + 1
			} else {
				bits := 4*c + hi>>2
				dist = int((4+hi&3)<<(bits+2)+uint(r.bypass(bits-2))<<4+lo) + 1
			}
			m.reps = [4]int{dist, m.reps[0], m.reps[1], m.reps[2]}
			m.after(9, 12)
		case c == 7:
			dist, n = m.reps[0], 1
			m.after(11, 13)
		case c < 12:
			n = int(2 + r.symbol(&m.repShort[align], 6))
			dist = m.repeat(c - 8)
			m.after(10, 13)
		default:
			n = 18 + d.length(&m.repFirst[align], &m.repLen, align)
			dist = m.repeat(c - 12)
			m.after(10, 13)
		}
		if uint(dist-1) >= uint(pos) {
			return fmt.Errorf("%w: distance %d at %d", ErrCorrupt, dist, pos)
		}
		if n > len(out)-pos {
			return fmt.Errorf("%w: a match runs past the block", ErrCorrupt)
		}
		to := out[pos : pos+n]
		pos += n
		if dist >= n {
			copy(to, out[pos-n-dist:])
			continue
		}
		from := out[pos-n-dist : pos]
		for done := dist; done < len(from); done *= 2 {
			copy(from[done:], from[:done])
		}
	}
	if !r.finish(d.out[blockEnd-tailLen : blockEnd]) {
		return fmt.Errorf("%w: the coder does not end with the block", ErrCorrupt)
	}
	d.pos = blockEnd
	return nil
}
