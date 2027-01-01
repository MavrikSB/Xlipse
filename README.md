<p align="center">
  <img src="assets/xlipse-logo.svg" alt="Xlipse" width="96" height="96">
</p>

<h1 align="center">Xlipse</h1>

<p align="center">
  Run unmodified iOS natively on Exynos Galaxy phones, inside an ordinary app.<br>
  Made for Samsung's Xclipse GPU.<br>
  No flashing. No root. No CPU emulation.
</p>

<p align="center">
  <a href="https://github.com/MavrikSB/Xlipse/releases/latest">Download APK</a> ·
  <a href="https://mavriksb.github.io/">Website</a> ·
  <a href="KNOWN-ISSUES.md">Known Issues</a> ·
  <a href="XLIPSE.md">What Changed in Each Release</a> ·
  <a href="https://github.com/MavrikSB/Xlipse/issues">Report a Bug</a>
</p>

---

Xlipse runs an unmodified iOS system on Samsung phones with an Exynos chip and an Xclipse GPU,
up to the Home Screen and apps, natively on the phone's arm64 CPU. There is no CPU emulation and
no hypervisor: a small program, `ikernel`, stands in for Apple's XNU kernel, and iOS's Metal
graphics are drawn by the Xclipse through Vulkan.

Xlipse is a fork of [iDroid](https://github.com/tiann/iDroid) by tiann and its contributors, who
wrote most of this code. It is a separate project: iDroid's authors do not make, test or support
it, so please report problems with Xlipse here and not to them.

> **Work in progress.** Expect rough edges and missing features. Xlipse contains no Apple
> software: the app downloads the firmware directly from Apple's servers onto your phone.

## Supported phones

Xlipse starts only on Samsung phones with one of these chips:

| Chip | GPU | Phones, for example |
| --- | --- | --- |
| Exynos 2200 | Xclipse 920 | Galaxy S22 series, Exynos version |
| Exynos 2400, 2400e | Xclipse 940 | Galaxy S24 and S24+, Exynos version, **the test phone** |
| Exynos 2500 | Xclipse 950 | |
| Exynos 2600 | Xclipse 960 | |

Only the Galaxy S24 (SM-S921B, Android 15) is tested for each release. Snapdragon versions of the
same phones do not work; use [iDroid](https://github.com/tiann/iDroid) there.

## How fast it is

Version 0.12-xlipse48 on a Galaxy S24, after 6 to 10 minutes of nonstop use with the phone at
45 °C:

| | 0.12-xlipse47 | 0.12-xlipse48 |
| --- | --- | --- |
| Swiping pages | 36 fps | **66 fps** |
| Scrolling | 42 fps | **74 fps** |
| Opening apps | 43 fps | **63 fps** |

Dragging pages reaches up to 121 fps before the phone gets hot. When it is hot, Android slows the
processor down and there are short hitches. How this was measured is in [XLIPSE.md](XLIPSE.md).

## What it can do

- **Ordinary app, no flashing or root.** Your Android system and data stay untouched. iOS keeps
  running while Xlipse is in the background, and shuts down when you close Xlipse.
- **Native speed.** iOS code runs directly on the phone's CPU with no instruction translation.
- **Graphics on the Xclipse, up to 120 Hz.** Metal runs on the GPU through Vulkan.
- **Full-screen touch, gestures, keys and sound.** iOS's edge swipes, the volume keys, the speaker
  and haptics.
- **Internet access.** iOS apps share the phone's network connection.
- **Install `.ipa` apps.** Share an unencrypted `.ipa` file to Xlipse, or open it with *"Install in
  iOS"*. App Store downloads are encrypted and will not run.
- **Tweaks.** The package environment is installed from iOS itself, through **Settings → Device → Package environment**,
  and is off until you choose it.
- **Several systems.** iOS 27.2.1 (iPhone 14) is the default and the most complete. iOS 18.6.2 is a
  second iPhone beside it, without Bluetooth, CarPlay, the Apple Watch link, AirDrop, packages,
  the Dynamic Island and other screen sizes. iPadOS, macOS and watchOS are experimental. tvOS and HomeView come from iDroid and are not tested in Xlipse.
  They are installed side by side, and one runs at a time.

## How it works

Galaxy phones and Apple's devices share the arm64 architecture, so Xlipse replaces only the kernel:

- **`ikernel` plays XNU.** Every system call iOS makes is intercepted via `seccomp` and answered by
  `ikernel` (BSD calls, Mach IPC, IOKit, and more).
- **Real processes.** Each iOS process runs as a Linux process inside the app's sandbox, sharing
  kernel state through shared memory.
- **Metal on the Xclipse.** Metal is translated to Vulkan through
  [reims-vgpu](https://github.com/steelbrain/reims-vgpu) and `metal2vulkan`, with patches for
  Samsung's driver.
- **Hardware described, not emulated.** The display, touch, keys, speaker and sensors are exposed
  to iOS as its own devices.

For technical details, see [docs/architecture.md](docs/architecture.md) and
[gpu/README.md](gpu/README.md).

## Requirements

The setup guide in the app checks your phone.

| Requirement | Details |
| --- | --- |
| **Chip** | Exynos 2200, 2400, 2400e, 2500 or 2600 with its Xclipse GPU |
| **Memory** | 8 GB recommended |
| **Free storage** | 50 GB for iOS, less with a firmware file you already have. More for another system beside it |
| **Firmware** | Downloaded from Apple's servers during setup, about 11 GB for iOS (Apple's software, under Apple's license; complying with that license is up to you) |

## Getting started

1. Download the latest `Xlipse-*.apk` from
   [Releases](https://github.com/MavrikSB/Xlipse/releases/latest), install it, and open it. A newer
   version installs over the old one and keeps your iOS data.
2. Follow the setup guide: it checks the phone, lifts Android's limit on child processes,
   downloads the firmware and prepares it on the phone.
3. **Boot.** The first boot of iOS takes a few minutes at the Apple logo. Later boots take under a
   minute.
4. Settings are behind the button on the start menu, or a long press on Xlipse's icon.

### Getting back to Android

Leave Xlipse the way you leave any app, with the Android home gesture or the recents button, then long press the Xlipse icon on your home screen, open Settings, and scroll to the bottom of the first page. **Shut down all instances** stops the running systems, the GPU host and the background service, then closes the app, and you are back on Android. Apps and data stay where they are.

The Android back button will not do it. On iPhone it sends the iOS home command, which keeps you inside.

Swiping the app away is not the same thing either. iOS keeps running in the background until you shut it down, unless you turn on **Shut down iOS on swipe** under Settings, Navigation and input.

If you want the space back rather than a way out, delete the system instead: Settings, Device, **Delete a system**.

### External keyboards

Connect a physical keyboard to Android before boot or while iOS is running. The phone
accepts up to eight keyboards independently, including standalone keypads that
Android identifies by their ten numeric keypad keys. To select a layout in iOS, open
**Settings → General → Keyboard → Hardware Keyboard**. Android forwards key presses.
iOS handles input methods and key repeat. Leaving the panel releases held keys.
Unplugging the last keyboard removes it from iOS and restores software input.
Android can reserve system shortcuts and some keyboards handle Fn internally. Lock lights
can follow iOS only when Android exposes them as individually controllable lights.

### External mice

Connect a mouse to Android before or while iOS is running. iOS receives up to eight
independent mice with relative movement, horizontal and vertical scrolling and up to
eight buttons when Android delivers the extra buttons as distinct keys. Apps can
use `GCMouse` directly. Xlipse does not draw a cursor or turn clicks into touches.
If a typing keyboard also advertises a mouse, its pointer appears only after actual
movement, a mouse button press or scrolling. Typing alone does not capture the pointer.

For the iPhone system pointer, enable **Settings → Accessibility → Touch → AssistiveTouch**
in iOS. **Pointer Style** controls automatic hiding. **Always Show Menu** controls the
floating menu button.

### Stylus

An Android stylus such as the S Pen is an Apple Pencil on the iPad, with pressure, tilt,
hovering and the eraser. A click of the pen's button is the Pencil's double-tap (in Notes,
for example, it switches to the eraser and back). The iPhone and the Mac take no Apple Pencil,
so there the pen is a mouse: hovering moves the pointer, the tip taps (the Mac's left
button), and a click of the pen's button, or the tip with the button held, is a right click. The iPhone shows its
pointer only with AssistiveTouch on, as for a mouse.

### Game controllers

Connect up to four controllers to Android before boot or while iOS is running.
Each has its own sticks, triggers, buttons, player indicator and vibration output.
Disconnecting one releases its controls without resetting the others. Games use the
system Game Controller framework. Controller-specific features depend on what Android
exposes. Player lights and independent motors require support from the controller and
Android. Nintendo player assignment stays in iOS because Android's Switch LED driver can
block input across the entire phone. Xlipse never opens a light session on these
controllers or drives raw brightness LEDs as player indicators. Rumble needs Android
to expose a controller vibrator. For instance, a Switch-compatible controller can
provide motion but not vibration on a kernel built without Nintendo force feedback.

A left and right Joy-Con automatically share one slot. Existing pairs stay together.
Disconnect either half to use the other separately. With several unmatched
halves, Android device order decides the pairs.

On Android 12 or later, controllers can supply their own accelerometer and gyroscope
and receive RGB light commands. DualShock 4 and DualSense touchpads need absolute
Android touchpad events. Elite paddles and M1–M4 need distinct key codes. Buttons
that firmware maps to the same codes as face buttons remain indistinguishable.
An unambiguously matched USB controller headset can play the guest's audio. Other
audio routes stay with Android. There is no controller microphone input, programmable
DualSense trigger resistance, HD audio haptics or vendor configuration editor.

For local builds, run `scripts/build-gamepad.sh` before `scripts/build-apk.sh` to include
the feedback plug-in. No USB takeover or root is needed.

### Troubleshooting and bug reports

Read [KNOWN-ISSUES.md](KNOWN-ISSUES.md) first. Right after the problem, before reopening the app
(each boot overwrites the log), long-press Xlipse's icon → **Settings** → **Feedback and
diagnostics** → **Share logs**. Attach the ZIP to a
[bug report](https://github.com/MavrikSB/Xlipse/issues/new/choose).

## Documentation

| Document | Contents |
| --- | --- |
| [XLIPSE.md](XLIPSE.md) | What each Xlipse release changed and why, with measurements |
| [KNOWN-ISSUES.md](KNOWN-ISSUES.md) | Known issues and what a phone needs |
| [docs/building.md](docs/building.md) | Building from source |
| [docs/development.md](docs/development.md) | Running tests, `ikernel` options and debugging |
| [docs/architecture.md](docs/architecture.md) | System internals and repository layout |
| [gpu/README.md](gpu/README.md) | Hardware rendering, GPU build and tests |
| [docs/gpu/README.md](docs/gpu/README.md) | GPU engineering notes |
| [CONTRIBUTING.md](CONTRIBUTING.md) | Licensing rules, DCO sign-off, and clean-room policy |

Some names inside the code still say `idroid`, such as the Java package `dev.idroid.panel` and the
`IDROID_*` variables. They are kept so that updates keep your iOS data and iDroid's fixes can be
merged.

## Legal

Xlipse is an independent project, not affiliated with or endorsed by iDroid, Samsung, Apple or
Google. iOS, iPhone, iPad, iPadOS, Mac, macOS, Apple Watch, watchOS, Apple TV and tvOS are
trademarks of Apple Inc.; Android is a trademark of Google LLC; Samsung, Galaxy, Exynos and Xclipse
are trademarks of Samsung Electronics.

This repository contains no firmware and no code of Apple's. `kernel/gen/` holds names of
system calls and MIG routines taken from the tables in Apple's open-source XNU;
`gpu/bundle/compat/` declares a few calls and records as those sources give them, and names
one class of the firmware's IOGPU framework, for the link.

The Android robot is reproduced or modified from work created and shared by Google and used
according to terms described in the
[Creative Commons 3.0 Attribution License](https://creativecommons.org/licenses/by/3.0/).

## License

Copyright (C) 2026 the iDroid authors and the Xlipse authors (each commit's author, in the git
history).

Xlipse is free software: you can redistribute it and/or modify it under the terms of the
GNU General Public License as published by the Free Software Foundation, either version 3
of the License, or (at your option) any later version ([LICENSE](LICENSE)). It is
distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the
implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. Each source file
names its license on its first line (`SPDX-License-Identifier`).

The name "iDroid" and its picture belong to the iDroid project, and its license grants no rights to
them ([TRADEMARKS.md](TRADEMARKS.md)). Xlipse uses the name only to say where it comes from.

Other people's work in the repository and in the app stays under its own license:

- `gpu/patches/` holds changes to `reims-vgpu` and `metal2vulkan`, which are their authors'
  under the GNU GPL (version 2 or later) or LGPL (version 3 or later); the patches, and
  `gpu/bundle/compat/` that the bundle's build uses, carry those licenses
  (`GPL-2.0-or-later OR LGPL-3.0-or-later`). The app carries the two built from their
  sources at the commits `gpu/sources.lock` pins, with these patches.
- `tools/fwprep/aea/` is blacktop's, under the MIT license
  ([its LICENSE](tools/fwprep/aea/LICENSE)).
- `kernel/gen/unicode_names.inc` is data of the Unicode Character Database, under the
  Unicode License V3 ([its text](kernel/gen/UNICODE-LICENSE.txt)).

Contributions are under the license of the files they change, signed off under the
Developer Certificate of Origin: [CONTRIBUTING.md](CONTRIBUTING.md).
