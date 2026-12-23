// SPDX-License-Identifier: GPL-2.0-or-later

package lzraven

import "encoding/binary"

const (
	probBits  = 14
	probScale = 1 << probBits
	probMask  = probScale - 1

	ransLow = 1 << 32
)

type cdf [4]uint64

const (
	lanes    = 0x0001_0001_0001_0001
	laneTops = 0x8000 * lanes
)

func (c *cdf) at(i uint) uint64 { return c[i>>2&3] >> (i & 3 * 16) & 0xffff }

func makeCDF(entries [16]uint16) (c cdf) {
	for i, v := range entries {
		c[i/4] |= uint64(v) << (i % 4 * 16)
	}
	return c
}

var cdfLow, cdfHigh = func() (lo, hi [16]uint16) {
	for j := range uint16(16) {
		lo[j], hi[j] = 32*(j+1), probScale-32*(15-j)
	}
	return lo, hi
}()

var lowWords, highWords = makeCDF(cdfLow), makeCDF(cdfHigh)

type ransDecoder struct {
	states [8]uint64
	slot   uint
	words  []byte
	short  bool
}

func (d *ransDecoder) start(payload []byte) bool {
	if len(payload) < 4 || len(payload)%4 != 0 {
		return false
	}
	d.words, d.short, d.slot = payload[4:], false, 0
	d.states[0] = uint64(binary.LittleEndian.Uint32(payload))
	for i := 1; i < 8; i++ {
		lo := d.bypassFrom(0, 32)
		k := uint(d.bypassFrom(0, 5))
		hi := d.bypassFrom(0, k)
		d.states[i] = (1<<k|hi)<<32 | lo
	}
	return !d.short
}

func (d *ransDecoder) refill(x uint64) uint64 {
	if len(d.words) < 4 {
		d.short = true
		return x << 32
	}
	w := binary.LittleEndian.Uint32(d.words)
	d.words = d.words[4:]
	return x<<32 | uint64(w)
}

func (d *ransDecoder) bypassFrom(slot, bits uint) uint64 {
	if bits == 0 {
		return 0
	}
	x := d.states[slot&7]
	if x < ransLow {
		x = d.refill(x)
	}
	d.states[slot&7] = x >> bits
	return x & (1<<bits - 1)
}

func (d *ransDecoder) bypass(bits uint) uint64 {
	s := d.slot
	d.slot = s + 1
	return d.bypassFrom(s, bits)
}

func (d *ransDecoder) bit(prob *uint16) bool {
	s := d.slot & 7
	d.slot++
	x := d.states[s]
	if x < ransLow {
		x = d.refill(x)
	}
	p, r := uint64(*prob), x&probMask
	if r < p {
		d.states[s] = p*(x>>probBits) + r
		*prob += (probScale - *prob) >> 5
		return true
	}
	d.states[s] = (probScale-p)*(x>>probBits) + r - p
	*prob -= *prob >> 5
	return false
}

func (d *ransDecoder) symbol(c *cdf, rate uint) uint {
	s := d.slot & 7
	d.slot++
	x := d.states[s]
	if x < ransLow {
		x = d.refill(x)
	}
	r := x & probMask

	at := r*lanes | laneTops
	c0, c1, c2, c3 := c[0], c[1], c[2], c[3]
	t0, t1, t2, t3 := (at-c0)&laneTops, (at-c1)&laneTops, (at-c2)&laneTops, (at-c3)&laneTops
	sym := uint((t0>>15 + t1>>15 + t2>>15 + t3>>15) * lanes >> 48)

	var cum uint64
	if sym != 0 {
		cum = c.at(sym - 1)
	}
	d.states[s] = (c.at(sym)-cum)*(x>>probBits) + r - cum

	round := uint64(1)<<rate - 1
	keep := (0xffff >> rate) * uint64(lanes)
	round *= lanes
	c[0] = adapt(c0, t0, lowWords[0], highWords[0], round, keep, rate)
	c[1] = adapt(c1, t1, lowWords[1], highWords[1], round, keep, rate)
	c[2] = adapt(c2, t2, lowWords[2], highWords[2], round, keep, rate)
	c[3] = adapt(c3, t3, lowWords[3], highWords[3], round, keep, rate)
	return sym
}

func adapt(c, below, low, high, round, keep uint64, rate uint) uint64 {
	mask := below - below>>15 | below
	down := (c - low + round) & mask
	up := (high - c + round) &^ mask
	return c - down>>rate&keep + up>>rate&keep
}

func (d *ransDecoder) finish(tail []byte) bool {
	if d.short || len(d.words) != 0 {
		return false
	}
	for i, x := range d.states {
		if x>>32 != 1 {
			return false
		}
		binary.LittleEndian.PutUint32(tail[4*i:], uint32(x))
	}
	return true
}
