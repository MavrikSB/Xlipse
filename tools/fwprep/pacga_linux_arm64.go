// SPDX-License-Identifier: GPL-3.0-or-later

//go:build cgo

package main








































































import "C"



func pacgaByCore() []coreCode {
	var got [C.kCores * C.kAsks]C.struct_answer
	C.ask_twice(&got[0])
	var cores []coreCode
	for i, a := range got {
		if a.state != 0 {
			cores = append(cores, coreCode{i % C.kCores, uint64(a.code), a.state == C.kTraps})
		}
	}
	return cores
}
