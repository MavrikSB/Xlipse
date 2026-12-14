// SPDX-License-Identifier: GPL-3.0-or-later

//go:build !(linux && arm64 && cgo)

package main

func pacgaByCore() []coreCode { return nil }
