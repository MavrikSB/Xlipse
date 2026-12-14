// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"fmt"
	"strings"
)

type coreCode struct {
	cpu   int
	code  uint64
	traps bool
}

func coresDiffer(cores []coreCode) bool {
	for _, c := range cores {
		if c.traps != cores[0].traps || !c.traps && c.code != cores[0].code {
			return true
		}
	}
	return false
}

func describeCores(cores []coreCode) string {
	var parts []string
	for i := 0; i < len(cores); {
		end := i + 1
		for end < len(cores) && cores[end].cpu == cores[end-1].cpu+1 && !coresDiffer(cores[i:end+1]) {
			end++
		}
		which := fmt.Sprintf("cpu %d", cores[i].cpu)
		if end > i+1 {
			which += fmt.Sprintf("-%d", cores[end-1].cpu)
		}
		answer := "traps"
		if !cores[i].traps {
			answer = fmt.Sprintf("%08x", cores[i].code>>32)
		}
		parts = append(parts, which+" "+answer)
		i = end
	}
	return strings.Join(parts, ", ")
}
