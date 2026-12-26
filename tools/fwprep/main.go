// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"fmt"
	"os"
)

func main() {
	if len(os.Args) < 2 {
		usage()
	}
	var err error
	switch os.Args[1] {
	case "install":
		err = install(os.Args[2:])
	case "ls":
		err = ls(os.Args[2:])
	case "extract":
		err = extractCmd(os.Args[2:])
	case "ota":
		err = otaCmd(os.Args[2:])
	case "tv-graphics":
		err = tvGraphicsCmd(os.Args[2:])
	case "tv-binary":
		err = tvBinaryCmd(os.Args[2:])
	case "dmg":
		err = dmgCmd(os.Args[2:])
	case "mac-apps":
		err = macAppsCmd(os.Args[2:])
	case "cache":
		err = cacheCmd(os.Args[2:])
	case "camera":
		err = cameraCmd(os.Args[2:])
	case "registry":
		err = registryCmd(os.Args[2:])
	case "data":
		err = dataCmd(os.Args[2:])
	case "decrypt":
		err = decryptCmd(os.Args[2:])
	case "watch-timer":
		err = watchTimerCmd()
	case "job":
		err = jobCmd(os.Args[2:])
	case "locale":
		err = localeCmd(os.Args[2:])
	case "wifi":
		err = wifiCmd(os.Args[2:])
	case "sileo":
		err = sileoCmd(os.Args[2:])
	default:
		usage()
	}
	if err != nil {
		fmt.Fprintln(os.Stderr, "fwprep:", err)
		fmt.Println("error", err)
		os.Exit(1)
	}
}

func usage() {
	fmt.Fprintln(os.Stderr, `usage: fwprep install -firmware DIR -root DIR -ikernel PATH [-device MODEL]
       fwprep ls IMAGE [PATH]
       fwprep extract IMAGE DEST [PATH]
       fwprep ota OTA.aea DEST [DEVICETREE]
       fwprep tv-graphics WATCH.bundle TV.bundle
       fwprep tv-binary IOS.bin TV.bin
       fwprep dmg IMAGE DEST
       fwprep mac-apps HOME NAME.dmg
       fwprep decrypt IMAGE.aea OUT
       fwprep cache [-from SRC | -patch-only] [-ldar] [-nopauth] [-nolse2] DIR
       fwprep camera ROOT PROVIDER CAPABILITIES.json [-microphone]
       fwprep registry DEVICETREE OUT.bin
       fwprep registry -root DIR [DEVICETREE]
       fwprep data -root DIR -ikernel PATH [-lockscreen] [-island-fill yes|no|keep]
       fwprep watch-timer < watch-timer-preferences
       fwprep job -root DIR [-packages] [-carplay] [-watch-companion] [-island-fill yes|no] [-lockscreen yes|no]
       fwprep locale -root DIR [-locale L] [-languages A,B] [-hour24 yes|no] [-dark yes|no]
       fwprep wifi -root DIR [-remove]
       fwprep sileo list
       fwprep sileo tar DOWNLOADS > JB.tar`)
	os.Exit(2)
}
