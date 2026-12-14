<p align="center">
  <img src="assets/xlipse-logo.svg" alt="Xlipse" width="96" height="96">
</p>

<h1 align="center">Xlipse</h1>

<p align="center">
  Run unmodified iOS natively on Samsung Exynos phones with an Xclipse GPU, inside an ordinary app.<br>
  No flashing. No root. No CPU emulation.
</p>

<p align="center">
  <a href="https://github.com/MavrikSB/Xlipse/releases/latest">Download APK</a> ·
  <a href="KNOWN-ISSUES.md">Known Issues</a> ·
  <a href="XLIPSE.md">What changed</a> ·
  <a href="https://github.com/MavrikSB/Xlipse/issues">Issues</a>
</p>

---

Xlipse runs an unmodified iOS system on your Galaxy phone, up to the Home Screen and apps,
natively on its arm64 CPU and its AMD-based Xclipse GPU, inside an ordinary app, without root or
flashing. There is no CPU emulation and no hypervisor: a small program, `ikernel`, stands in for
Apple's XNU kernel, and Metal is translated to Vulkan for the Xclipse.

Xlipse is built on [iDroid](https://github.com/tiann/iDroid) and made for one kind of phone:
Samsung's Exynos chips with an Xclipse GPU (Exynos 2200, 2400, 2400e, 2500 and later). It is
developed and tested on a Galaxy S24 (Exynos 2400, Xclipse 940). It does not start on other
phones.

> **Work in progress.** Expect rough edges and missing features. Xlipse contains no Apple
> software: the app downloads the firmware directly from Apple's servers onto your phone.

## Why Xlipse on an Exynos Galaxy

iDroid is made for many phones at once, and none of its choices are made for the Xclipse. On an
Exynos phone, iDroid v0.5 lags and freezes; Xlipse is iDroid changed for the Xclipse, from logs of real
S24 boots:

- **A boot that is not flooded.** In iDroid v0.5 on some Xclipse based Samsung phones, iOS's camera daemon compiles about
  4,600 GPU pipelines in the first 15 seconds while the window server waits, and the screen gets
  1 to 16 frames a second. Xlipse starts with iOS's camera off (a switch in Settings), and gives
  the camera daemon's GPU work a lower priority than the window server's.
- **Pipelines compiled for the Exynos's ten cores.** Six compile threads instead of four, and
  no app's compiles take the last one, so backboardd's own pipelines are not held up while an
  app opens. Compiled pipelines are kept across boots and updates.
- **The Xclipse's own features.** The Xclipse has Vulkan's attachment feedback loop: Core
  Animation's in-place reads run in one render pass, and Safari's wide-colour (XR10) blends that
  Vulkan cannot do in fixed function run in the shader instead of being refused. On iDroid
  v0.5 those pipelines were refused, and Safari's page went blank.
- **Xclipse GPU paths.** A switch in Settings lets iOS draw Core Animation's precompiled
  pipelines and SwiftUI's RenderBox on the GPU, which iDroid keeps on the CPU on every phone.
  If iOS cannot draw that way, Xlipse turns the switch off by itself and restarts iOS.
- **Smooth, not just fast.** iOS runs at a steady 60 at first: at 120 Hz the heaviest scenes
  came at an uneven 80 to 100 frames a second on the S24. Performance hints keep the CPU's clocks
  up while frames run late, and iOS's background work goes to the efficiency cores.
- **Light on the GPU when you want it.** iOS 27's Liquid Glass is on, as on an iPhone; turning
  it off in Settings (iOS's Reduce Transparency) halves the window server's GPU time on your Samsung device.
  "Motion" can turn iOS's zooms into fades, and iOS draws at the width of your panel, not wider.
- **Haptics that play.** Music Haptics' beats play as taps over the vibration, at a strength
  the S24's motor can be felt at, in time with the sound.
- **A Home Screen that stays whole.** iDroid's guest memory-pressure killer is left off, so an
  8 GB phone keeps its wallpaper and widgets.
- **Logs that survive a restart.** The previous boot's logs are kept and shared with the
  current one's.

Everything iDroid's main branch has is merged in (up to iDroid's commit `bb5e85d`, v0.6), and Xlipse installs as
its own app, next to iDroid if you have it. [XLIPSE.md](XLIPSE.md) lists every change with the
log or reason behind it.

## What it can do

- **Ordinary app, no flashing or root.** Your Android system and data stay untouched.
  Switching away keeps iOS running in the background; force-stopping or uninstalling the app
  shuts it down cleanly.
- **Native speed.** iOS code runs directly on the Exynos's CPU with no instruction translation.
  After initial setup, iOS boots to the Home Screen in under a minute.
- **Graphics on the Xclipse, up to 120 frames a second.** Metal runs on the Xclipse through
  Vulkan at up to your screen's refresh rate, or a steady 60.
- **Full-screen touch, gestures, keys, sound and haptics.** Edge-to-edge around the camera
  cutout, iOS's edge swipes, Android's volume keys, iOS's audio through your speaker, and iOS's
  haptics on the phone's motor.
- **Internet access.** iOS apps share your phone's outbound connection, while internal listening
  services stay confined to loopback.
- **Install `.ipa` apps.** Share an `.ipa` file to Xlipse, or use Settings → Install IPA, to
  install unencrypted builds onto the Home Screen. (App Store downloads are encrypted and will not
  run.) The same installer takes IPA-format `.tipa` files.

## How it works

Galaxy phones and iPhones share the arm64 architecture, so Xlipse replaces only the kernel:

- **`ikernel` plays XNU.** Every system call iOS makes is intercepted via `seccomp` and
  answered by `ikernel` (BSD calls, Mach IPC, IOKit, and more).
- **Real processes.** Each iOS process runs as a Linux process inside the app's sandbox,
  sharing kernel state through shared memory.
- **Metal on the Xclipse.** Metal is translated to Vulkan through
  [reims-vgpu](https://github.com/steelbrain/reims-vgpu) and
  [metal2vulkan](https://github.com/steelbrain/metal2vulkan), and runs on Samsung's Xclipse
  driver.
- **Hardware described, not emulated.** The display, touch, volume keys, speaker, motor and
  motion sensors are exposed directly to iOS as its own devices.

For technical details, see [docs/architecture.md](docs/architecture.md) and
[gpu/README.md](gpu/README.md).

## Requirements

The in-app setup guide checks your phone automatically.

| Requirement | Details |
| --- | --- |
| **Phone** | A Samsung Galaxy with an Exynos chip and an Xclipse GPU: the Exynos versions of the Galaxy S22 and S24 series, the Galaxy S24 FE and others with the Exynos 2200, 2400, 2400e or 2500 |
| **Kernel** | Linux 5.13 or later, or Android's 5.10 kernel |
| **Memory** | 8 GB RAM |
| **Free storage** | 50 GB free (less when using a local IPSW file) |
| **Firmware** | iOS 27.2.1 for iPhone 14, downloaded from Apple's servers during setup (Apple's software, under Apple's license; complying with that license is up to you) |

## Getting started

1. Download the latest `Xlipse-*.apk` from
   [Releases](https://github.com/MavrikSB/Xlipse/releases/latest), install it, and open it.
2. Follow the first-run setup guide:
   - **Check phone:** checks the chip and GPU, kernel, memory and storage.
   - **Allow processes:** lifts Android's child-process ("phantom process") limit in Developer
     options (over ADB on Android 12) and allows background running.
   - **Get firmware:** downloads the required firmware (~11 GB, resumable) from Apple's servers,
     or lets you pick a local IPSW file already on your phone.
   - **Prepare:** unpacks and prepares the firmware on the phone (a few minutes).
3. **Boot iOS.** The first boot takes several minutes at the Apple logo, like setting up a newly
   restored iPhone. Later boots take under a minute and go straight to the Home Screen.

### Troubleshooting and bug reports

Read [KNOWN-ISSUES.md](KNOWN-ISSUES.md) before opening an issue. To share logs, long-press
Xlipse's icon → **Settings** → **Share logs** after the problem, and attach the ZIP to a
[bug report](https://github.com/MavrikSB/Xlipse/issues/new/choose).

## Building from source

```sh
scripts/gpu-sources.sh          # the GPU sources at their pinned commits, with gpu/patches applied
python scripts/build-xlipse.py  # -> build/xlipse/xlipse.apk
```

It needs the Android SDK (platform 36, build tools, NDK), Go, Rust's toolchain that
`work/src/reims-vgpu` names with the `aarch64-linux-android` target, and Java. The iOS-side pieces
built with Apple's SDK (the Metal bundle, the speaker driver, the camera provider, the IPA
installer, the DNS bridge) come from iDroid's v0.5 APK, which the script downloads and checks
by its SHA-256. The APK is signed with `build/xlipse.keystore`, made on the first build.

## Documentation

| Document | Contents |
| --- | --- |
| [XLIPSE.md](XLIPSE.md) | Every change Xlipse makes, with the logs and reasons behind it |
| [KNOWN-ISSUES.md](KNOWN-ISSUES.md) | Known issues and the phone's requirements |
| [gpu/README.md](gpu/README.md) | Hardware rendering on the Xclipse, GPU build, tests and frame-rate measurements |
| [docs/gpu/README.md](docs/gpu/README.md) | How the translator uses the Xclipse |
| [docs/building.md](docs/building.md) | Building the parts and deploying from a computer |
| [docs/development.md](docs/development.md) | Running tests, `ikernel` options, remote panel and audio tools, debugging |
| [docs/architecture.md](docs/architecture.md) | System internals, the Android app, host links and the repository's layout |
| [CONTRIBUTING.md](CONTRIBUTING.md) | Licensing rules, DCO sign-off and the clean-room policy |

## Legal

Xlipse is an independent project, not affiliated with or endorsed by Apple, Google, Samsung,
AMD or the iDroid project. iOS and iPhone are trademarks of Apple Inc.; Android is a trademark of
Google LLC; Galaxy, Exynos and Xclipse are trademarks of Samsung Electronics.

This repository contains no firmware and no code of Apple's. `kernel/gen/` holds names of system
calls and MIG routines taken from the tables in Apple's open-source XNU; `gpu/bundle/compat/`
declares a few calls and records as those sources give them, and names one class of the
firmware's IOGPU framework, for the link.

The Android robot in the app's icon is reproduced or modified from work created and shared by
Google and used according to terms described in the
[Creative Commons 3.0 Attribution License](https://creativecommons.org/licenses/by/3.0/).

## License

Copyright (C) 2026 the iDroid authors and the Xlipse authors (each commit's author, in the git
history).

Xlipse is free software: you can redistribute it and/or modify it under the terms of the GNU
General Public License as published by the Free Software Foundation, either version 3 of the
License, or (at your option) any later version ([LICENSE](LICENSE)). It is distributed in the hope
that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. Each source file names its license on its
first line (`SPDX-License-Identifier`).

Xlipse is a changed version of iDroid. As section 7(e) of the GPL allows, iDroid's license grants
no rights under trademark law to the name "iDroid" or to its picture, so Xlipse has a name and an
icon of its own ([TRADEMARKS.md](TRADEMARKS.md)).

Other people's work in the repository and in the app stays under its own license:

- `gpu/patches/` holds changes to `reims-vgpu` and `metal2vulkan`, which are their authors' under
  the GNU GPL (version 2 or later) or LGPL (version 3 or later); the patches, and
  `gpu/bundle/compat/` that the bundle's build uses, carry those licenses
  (`GPL-2.0-or-later OR LGPL-3.0-or-later`). The app carries the two built from their sources at
  the commits `gpu/sources.lock` pins, with these patches.
- `tools/fwprep/aea/` is blacktop's, under the MIT license
  ([its LICENSE](tools/fwprep/aea/LICENSE)).

Contributions are under the license of the files they change, signed off under the Developer
Certificate of Origin: [CONTRIBUTING.md](CONTRIBUTING.md).
