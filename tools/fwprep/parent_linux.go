// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"errors"
	"os"
	"runtime"
	"strconv"

	"golang.org/x/sys/unix"
)

func endWithParent() error {
	runtime.LockOSThread()
	if err := unix.Prctl(unix.PR_SET_PDEATHSIG, uintptr(unix.SIGKILL), 0, 0, 0); err != nil {
		return err
	}
	if want := os.Getenv("FWPREP_PARENT"); want != "" && strconv.Itoa(os.Getppid()) != want {
		return errors.New("the kernel that asked for the disk image has ended")
	}
	return nil
}
