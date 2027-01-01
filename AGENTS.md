# AGENTS.md

Guidance for coding agents working in the Xlipse repository (iDroid for Samsung Exynos phones with an Xclipse GPU). Read this file first; load the
deeper references under `docs/` and `gpu/` only when your task touches those areas.
[XLIPSE.md](XLIPSE.md) records every Xlipse release and why each change was made.

## Project overview

iDroid runs the user space of an unmodified iOS firmware (`iOS 27.2.1` / `24B156` for
`iPhone14,7`) natively on arm64 Android inside an ordinary app, without root or CPU
emulation:

- **`ikernel`** (`kernel/`, C++20) stands in for XNU, trapping guest `svc #0x80` via
  `seccomp` and answering BSD syscalls, Mach traps, Mach IPC/MIG, `kqueue`/`kevent`,
  pthread workqueues, and IOKit.
- **Processes & state:** each iOS process is a Linux process (`fork`); shared kernel state
  (ports, messages, process table, surfaces) lives in one shared memory arena.
- **Firmware preparation:** `tools/fwprep` (Go) unpacks the IPSW's AEA/APFS images,
  prepares the dyld shared cache, builds the IOKit registry from the device tree, and
  initializes the Data volume.
- **Hardware rendering:** Metal runs on Android Vulkan through `reims-vgpu` + `metal2vulkan`
  (`gpu/`), falling back to CPU rendering when unavailable.

## Non-negotiable rules

- **Nothing of Apple's & license compatibility ([CONTRIBUTING.md](CONTRIBUTING.md)).**
  Never commit firmware binaries, libraries, shared cache, plists, images, device trees,
  anything extracted/decrypted/disassembled from firmware, keys/certificates, protection
  bypasses, code under a GPL-3.0-incompatible license, or code copied from Apple's APSL
  open sources (XNU, dyld, libdispatch, CF, etc.). Read Apple's open sources (e.g. under
  `work/src/`) only to understand behavior, then write clean-room code. Interface names,
  syscall/MIG numbers, and struct layouts are allowed when the file documents their origin
  (e.g. `kernel/gen/` from `tools/gen_*_names.py`).
- **License header on every new source file.** Put `SPDX-License-Identifier:` on line 1 (or
  line 2 after `#!`):
  - `GPL-3.0-or-later` everywhere by default.
  - `GPL-2.0-or-later OR LGPL-3.0-or-later` under `gpu/patches/` and `gpu/bundle/compat/`.
  - `MIT` under `tools/fwprep/aea/`.
  - `GPL-2.0-or-later` under `tools/fwprep/lzraven/`.
  - Code from another project (under a GPL-3.0-compatible license) keeps its copyright and
    license notice, and the commit states where it came from.
- **DCO sign-off.** Every commit must include a `Signed-off-by:` trailer (`git commit -s`).
- **Match XNU and firmware behavior.** Judge changes by what the firmware actually does.
  Behavior that differs from XNU needs a clear reason. Vendor- or device-specific switches
  on product paths need evidence that a general fix is not possible.
- **Keep `tools/fwprep` as the single source of truth.** Both the Android app
  (`libfwprep.so`) and computer-side scripts run `tools/fwprep`. Put new shared-cache code
  patches in `codePatches` in `tools/fwprep/cache.go` (apply incrementally with
  `fwprep cache -patch-only DIR`).
- **GPU patches live in `gpu/patches/`,** a series per upstream source: unnumbered
  `<slug>.patch` files (one change a patch) listed in apply order in `gpu/patches/NAME/series`.
  Work in `work/src/reims-vgpu` and `work/src/metal2vulkan` on the branch `idroid`, where each
  patch is a commit: a new change is a new commit, a change to an existing patch a `--fixup` of
  its commit squashed in (`git rebase -i --autosquash refs/idroid/base`). Then run
  `scripts/gpu-sources.sh save` to export the patches and update `series`
  ([gpu/README.md](gpu/README.md), "The patches"). Never commit anything under `work/` or
  `build/`.
- **Android app execution model.** `app/` (package `dev.xlipse.panel`, classes still in
  `dev.idroid.panel`) is Java 8, its screens moving to
  Kotlin and Compose (`app/src/dev/idroid/panel/ui/`), built by Gradle;
  `scripts/build-apk.sh` prepares what the APK carries and runs it. The app itself can only execute binaries packaged as native
  libraries (`lib/arm64/lib*.so`); however, `adb shell run-as dev.xlipse.panel` can execute
  binaries placed in `files/dev/` for fast iteration without rebuilding the APK.

## Repository map

| Path | Role |
| --- | --- |
| `kernel/` | `ikernel` (C++20 static arm64 binary): traps, BSD, Mach/IPC/MIG, VM, IOKit, IOSurface, host links; `kernel/gen/` holds generated tables |
| `app/` | Android app (`dev.xlipse.panel`, Java, Kotlin with Compose, JNI; built by Gradle): setup guide, boot, screen/display relay, touch, audio, IPA installer |
| `gpu/` | Hardware rendering: `gpu-host`, patches to `reims-vgpu`/`metal2vulkan`, iOS Metal bundle compat stubs, device records, GPU tests & perf scripts |
| `guest/` | iDroid code running inside iOS (arm64e, iOS SDK): AirDrop to Quick Share (`guest/airdrop/`), HEVC encoder for screen mirroring (`guest/airplay/`), speaker audio and haptics plugin (`guest/audio/`), Camera2 capture provider (`guest/camera/`), mobile signal in the status bar (`guest/cellular/`), clipboard helper (`guest/clipboard/`), IPv4 DNS bridge (`guest/dns/`), GameController HID feedback plugin (`guest/gamepad/`), IPA installer daemon (`guest/installer/`), location daemon (`guest/location/`), Maps widget snapshot adapter (`guest/maps/`), Core Motion from host sensors (`guest/panel/`), IPA share sheet and Android Files provider (`guest/share/`) |
| `tools/fwprep/` | Firmware preparation tool (Go + cgo LZFSE), built for both Android and host |
| `tools/` | `panel.py` (panel/audio client), `display-relay.c`, `gen_logo.py`, `gen_*_names.py` |
| `fw/` | Firmware analysis (`isa_census.py`) |
| `scripts/` | Build, deploy, boot, test, and symbolication scripts (`device.sh` defines `IDROID_TARGET`) |
| `tests/` | `tests/guest/` (arm64e iOS self-checking tests), `tests/abi/` (programs run on both XNU and ikernel, whose records must agree) and `tests/host/` (ikernel unit tests on device) |
| `docs/` | Developer documentation (`architecture.md`, `building.md`, `development.md`, `gpu/`) |
| `spikes/` | Host capability probes (`p0probe.c`) and Camera2 stream smoke test (`camera/`) |
| `work/`, `build/` | Git-ignored working files (firmware, rootfs, `work/src/` reference repos) and build outputs |

## Quick commands

Target selection: `ANDROID_SERIAL` selects the device (default `emulator-5554`).
`IDROID_TARGET` selects where iOS lives (`shell` = `/data/local/tmp/idroid`, default;
`app` = app data dir via `run-as dev.xlipse.panel` — runs tests in `files/dev/` beside a
running app without killing it or rebuilding the APK; `local` = no device, this arm64 Linux
machine with the firmware in `work/local/root`, for `run.sh`/`test-guest.sh`/`test-host.sh`).

```sh
# Build
scripts/build.sh                    # ikernel -> build/android/ikernel
scripts/build-fwprep.sh             # fwprep -> build/{android,host}/fwprep
scripts/build-camera.sh             # Camera2 guest provider -> build/camera
scripts/build-airplay.sh            # screen mirroring encoder -> build/guest-airplay
scripts/build-audio.sh              # speaker driver -> build/guest-audio
scripts/build-gamepad.sh            # controller feedback plugin -> build/guest-gamepad
scripts/build-dns.sh                # DNS bridge for Network.framework -> build/guest-dns
scripts/build-installer.sh          # IPA installer, Maps widget, share/Files, sensors -> build/guest-installer
scripts/build-location.sh           # location daemon -> build/guest-location
scripts/build-cellular.sh           # mobile signal in the status bar -> build/guest-cellular
scripts/build-apk.sh                # Android APK -> build/apk/idroid.apk
scripts/build-guest.sh              # tests/guest -> build/guest (needs iOS SDK)

# Test & debug
scripts/test-guest.sh [test...]     # self-checking guest + host tests
scripts/test-abi.sh [test...]       # ABI tests: ikernel's answers against XNU's kept records
scripts/test-abi.sh xnu|record      # on a Mac: check / rewrite those records from its XNU
IDROID_TARGET=app scripts/test-guest.sh
IDROID_TARGET=local scripts/test-guest.sh   # on arm64 Linux, no device or adb
scripts/run.sh --log missing /usr/local/bin/foundation
scripts/boot.sh [ikernel args]      # boot full iOS as shell user (scripts/boot.sh stop)
scripts/demo.sh                     # install APK & open app (scripts/demo.sh stop)
scripts/sym.sh 0x18053efd8          # symbolize guest address against work/fw shared cache
```

## Gotchas (things that cost time)

- **Toybox `grep` on Android:** `a\|b` silently matches nothing. Use `grep -E 'a|b'` (and
  `-a` on logs), or pull the file and search on macOS.
- **Dumping guest stacks:** `adb shell kill -30 PID` (host PID of a guest process) writes
  every guest thread's PC and backtrace to the log; resolve addresses with `scripts/sym.sh`.
  Note: freezes the process for several seconds.
- **Guest `stderr` and `os_log`:** only reach the log with `--log trap` for programs named
  by `--only`. Add `--guest-env OS_ACTIVITY_DT_MODE=1` to route `os_log` to `stderr`.
- **Shared arena collisions:** `scripts/run.sh` under `shell` stops any booted `shell`
  system because they share the arena. Running a standalone guest beside a booted system
  requires `--scratch DIR` (done automatically by `IDROID_TARGET=app scripts/run.sh` and
  `scripts/test-gpu.sh`).
- **Slow `/proc` scans as app user:** walking all of `/proc` takes ~8 seconds on a phone
  (every other user's entry fails individually). Filter with `ps -o pid= -u $(id -u)` first.
- **Diagnosing slow boots:** a slow boot usually means a hung or crash-looping daemon, not
  heavy work. Check which daemon is restarting and watch for watchdogs at 10, 60, 240, and
  300 seconds.
- **First boot of a fresh Data volume:** migrates 49 system apps and takes minutes; on the
  emulator it runs ~3× slower if the app window is in front (every progress-bar frame crosses
  the panel link).
- **`launchd` job cache:** this firmware's `launchd` loads jobs **only** from
  `/System/Library/xpc/launchd.plist`. Dropping a plist in `LaunchDaemons` is ignored. Use
  `fwprep job` (or inspect `scripts/test-audio.sh` for temporary one-boot test jobs).
- **Code signing:** `dyld` refuses unsigned binaries inside the root; ad hoc signing
  (`codesign -s -`) is enough.

## Xlipse

Xlipse is iDroid v0.7.1 plus upstream main to `b8ea4818` (merged in 0.7-xlipse39, the second `/startscanning` pass; 40 took curated commits and PRs from main to `e8f8d3c0` without a full merge because the phone was disconnected, see the `/startscanning` bullet; `c8171364` in 38, `c47c1ea8` in 32, `aece28c`/v0.9 in 31, `18505b66` in 30, `f2adafd` in 26, cherry-picks in 29), plus 0.7-xlipse27's measured GPU paths (on by default since 0.7-xlipse28), made for Samsung phones with an Exynos chip
and an Xclipse GPU (Exynos 2200, 2400/2400e, 2500, 2600); it refuses to start anywhere else. The
test phone is a Galaxy S24, SM-S921B: Exynos 2400, Xclipse 940, Android 15.

- **No comments in code.** Source files carry the SPDX line and nothing else of the kind: no
  `//`, `/* */`, `/** */` or `#` comments, anywhere in Xlipse-owned trees (`app/`, `kernel/`,
  `gpu/host/`, `guest/`, `tools/`, `scripts/`, `tests/`) or in any line we author inside
  `gpu/patches/` (upstream comment lines inside patch context stay only because patches must
  apply to upstream sources). Shebangs, license lines and functional lines stay (`//go:build`,
  the cgo preamble, generated-file provenance). Never add comments; explain a change in the
  commit message and in the existing `.md` files (`XLIPSE.md`, `RELEASE.md`, this file, `docs/`),
  and do not create new `.md` files unless absolutely necessary.
- **Naming:** the app calls itself Xlipse in every user-facing string since 0.7-xlipse42 (the welcome screen, Settings, dialogs, notifications and all translations); only display text changed: the `dev.idroid.panel` package, `IDROID_*` environment variables, library names, guest paths and log tags stay. 41 was rolled back and its source is kept on `xlipse41-backup`.
- **43 (measured on the S24):** #2618 hand-grafted (guest frame-thread hint session + `psa_apptype` spawn plumbing; worst open/close frame 271→120 ms, guest session engaged in `gpu-host.log`), metal 0062–0064 re-taken from `xlipse41-backup` (clean Home/Weather/Settings/typing). #2617/#3356 frame pacing aborted: its graft needs intermediate iokit/input rework (unconfirmed swaps, connection generations) our tree lacks. Held: #3139, #3005 (patch doesn't apply to our `cache.rs`), #3006 (applicability unconfirmed).
- **44:** upstream v0.11.0 merged (`4dd8a9ad`, the 22 commits after `acd4dec5`); version base now `0.11-xlipse44`. The app layer is Xlipse's again (boot menu, simple dialogs, MavrikSB/Xlipse update feed, edge hold zones, GPU path switches opt-in with trial fallback, setup prompt), Sileo defaults on and is removed when off, the splash hands off at iOS's first frame with the chime 2 s later, and Root is attempted on demand. The December GPU pin rebase is still the open phone-measured step.
- **Build:** `python scripts/build-xlipse.py` gives `build/xlipse/xlipse.apk`, signed with
  `build/xlipse.keystore` (keep it: every update must be signed with the same key). After every
  build, also copy the APK raw to `C:\Users\asser\OneDrive\Desktop\Android projects\` named
  `Xlipse-<VERSION_NAME>.apk`, so the owner can grab it without digging through `build/`. The script
  builds the kernel, fwprep, the native helpers, the GPU libraries and `gpu-host` from this tree,
  stages them in `build/apk` and runs Gradle (`GRADLE=` names a local one). Every part that runs
  inside iOS, iPadOS, watchOS, tvOS and macOS comes from iDroid's v0.15.2 APK in `build/upstream/`
  (they need Xcode), and its wire version must match `reims-vgpu`'s. RADV goes in when
  `build/radv/libvulkan_radeon.so` exists.
- **Versions:** `VERSION_NAME`/`VERSION_CODE` in `scripts/build-xlipse.py`, e.g. `0.15-xlipse49`
  and `610`; each release adds 10 to the code. Write each release in `XLIPSE.md` and
  `RELEASE.md` (English, then Chinese).
- **The Xclipse GPU:** see "The GPU drivers since 49" below. Never ship a Vulkan feature path that has
  not run on an Xclipse turned on: fast pipeline linking (`VK_EXT_graphics_pipeline_library`,
  0.5-xlipse13) passed on an RTX 3050 and froze the S24 to a black screen.
- **Files the app writes into the iOS root must be readable by iOS.** ikernel answers `access()`
  from the guest's owner and mode bits (v0.7, #887), and the app's files are 0600 by default.
  Use `GuestFiles.readableByAll` (0.7-xlipse17: a 0600 Metal bundle left iOS with no GPU: a dark
  screen, red icons, no wallpaper).
- **Lifetime:** iOS keeps running while Xlipse is in the background (a foreground service),
  and shuts down when Xlipse is closed: swiped away from Recents or its screen finished.
- **Start-up:** a launch from the launcher opens `BootMenuActivity` (installed systems, a
  Settings button, the last-used system after 5 seconds unless touched); an intent with
  `BootMenuActivity.CHOSEN` skips it, as Settings' restart does. Past the first boot the splash
  hands over to iOS on its first frames (`PanelView.handOffEarly`), not at SpringBoard's
  `finishedstartup`. Settings → Lock screen at start (on by default) removes fwprep's
  `SBDontLockEver` managed preference before each boot (`GuestFiles.lockScreen`), as
  `fwprep data -lockscreen` does. iOS's lock screen still asks for a passcode none was set for,
  and any code opens it (#1321); the no-passcode AppleKeyStore answer (#1180) is not enough.
- **Edge gestures:** Android takes swipes that start in its own edge strips and no app can
  exclude the top or bottom ones (the top system-gesture inset is 0 on the S24; the status-bar
  window takes rim swipes, and a top exclusion rect changes nothing there), so `PanelView` moves
  iOS's edges inward: a touch starting within the top `TOP_PULL_MM` (14 mm) is held up to 70 ms
  and then delivered where it started (taps on buttons in the status-bar row, like jiggle mode's
  Cancel/Add pills at about 42 px, land on the button), unless it moves down past the touch slop,
  in which case it is sent from the top edge with interpolated moves so iOS's Control Center and
  Notification Center edge pans engage; a touch starting within `RIM_MM` (8 mm) of the bottom
  edge is sent as starting on that edge. Swiping Control Center down from the very top can still
  be taken by Android's status bar; starting just below it (the pull zone) is reliable. The left
  edge is excluded from Android's Back gesture while iOS shows. Bars stay hidden with
  swipe-to-reveal, so one edge swipe only shows Android's bars.
- **Display swaps:** a swap with no event to wait on goes to the CPU's panel, as in v0.5; v0.7's
  routing of these to the GPU host's display link (#1228) was refused by the host on the S24.
- **Diagnosing "no GPU":** `gpu-host.log` with no `client N opened` lines means iOS never opened
  the GPU. Boot once with `files/ikernel.args` set to `--log trap,missing,load`,
  `--only backboardd`, `--guest-env OS_ACTIVITY_DT_MODE=1` (one per line), read
  `files/ikernel.log`, then delete the args file.
- **Merging upstream:** Xlipse's sources carry no comments, so nearly every upstream change
  conflicts beside one. Merge with `-c merge.conflictStyle=diff3`, take upstream's side where
  Xlipse's differs from the base only by removed comments, then strip comments from every file the
  merge touched and check that clean files come out unchanged. Go reads `//go:build` lines and the
  block before `import "C"`: keep them. In the `f2adafd` merge (26), Install.app (share sheet,
  needs `actool`), the beta channel and upstream's camera switch were left out, `idroid-location`
  is built with Theos, and Wi-Fi has two bridges: upstream's `WifiLink` for every iOS boot and
  #1370's `WlanLink` only for CarPlay (`::idroid::wifi::` against Xlipse's `trap::wifi`). Left out
  of the `cf073b2` merge:
  `metal2vulkan` 0043 (pass tracing, diagnostics only) and 0044 (memoryless stores through
  secondary command buffers, a path the Xclipse has never run), `reims-vgpu` 0024 and the iPad's
  four-channel speaker (both inside iOS's bundles, which need Xcode and a new iDroid release),
  and #1568's audio and haptics rewrite (Xlipse keeps its own sync and Music Haptics gain).
  In the `18505b66` merge (30, two-phase: pin rebase deferred, see Pending Phase 2): the
  private Unix panel/audio sockets (#144) are taken with Xlipse's dynamic TCP port kept
  beside them (`files/panel.port`, `--panel-port` from `ikernel.args` still wins); the
  epoll peer watcher (#1829) and per-waiter wakeups (#1806) are taken with reply batching
  kept (pending replies flush at 64 or drain-end, then notify the one waiter); our inline
  `GpuPerf` gave way to upstream's `gpu_perf.hpp` (#1929); Turnip/PanVK/Mesa, the Vulkan
  shim/adapter files, `vulkanadapttest` and `docs/gpu/adreno-integer-words.md` were deleted
  again (Xclipse is Vulkan 1.3 already); the installer keeps Xlipse's pkgd service beside
  upstream's orientation-lock helper (one `main`); `docs/gpu/README.md` keeps Xlipse's
  S24/drag text. Watch for merge auto-takes that bypass conflict handling: renumbered
  patch adds/deletes and duplicated functions (`panel_key`, a second
  `onRequestPermissionsResult`, a dropped `mem_level` field) all appeared that way in 30
  and only the build caught them. In the `aece28c` merge (31): upstream's `cpu_topo.h`
  replacement was reverted to ours with their `qos_max_parallelism` ported in (their
  header dropped the tier machinery our QoS paths call); `scripts/gpu-sources.sh`,
  `scripts/test-gpu-patches.sh` and `gpu-patches.yml` stay at HEAD (numbered series);
  AudioLink keeps Xlipse's loop/haptics sync over upstream's rework; the v0.9 APK was
  inspected (still wire 3) but its bundles are not carried until measured on the S24;
  open-PR cherry-picks taken: #2188, #2204, #2196 (swizzle), #2140 tip only (the rest of
  its stack reworks the ring drain our batching depends on — deferred), #2197. In the
  `c47c1ea8` merge (32; the quick-actions grid landed and was reverted upstream, net
  clean): cherry-picks #2256 (retire wakes), #2245 (reclamation ring ABI for 27.2.1),
  #2235 (thread identifier/vm_read_overwrite), #2248 (macOS XPC consolidation), #2224
  (net/dns, with CarPlay `accessory_route` preserved in `connect_socket`); #2227 was
  skipped (fights the measured batching), #2258 is Mali-only. In the `c8171364` merge
  (38, first `/startscanning` pass): gpu/patches, sources.lock and gpu-sources tooling
  stay at HEAD (pin rebase #2242 is Phase 2); Gpu.java stays ours with
  cpuChosen/chooseCpu/cpuAllowed shims returning no; SetupActivity takes upstream
  (its NOTICE step is gone upstream; the chip gate is Setup.java's, untouched);
  HapticLink keeps ours; proc.cpp keeps our exec flow (shebang, tweak injection,
  no mem_level) and a `resolved` defined from path_buf for upstream's downstream
  code; gpu-host keeps reply batching grafted into upstream's seed/deferred
  delivery, the sleeping hint reporter, and the off-path present logger (its
  callers in auto-merged regions still reference them); GuestFiles keeps the Sileo
  staging (status merge, uicache stub, TERM-first respring); bsd_net keeps
  LOCAL_PEERCRED/FIONREAD shims over upstream's SO_TYPE handling; launchd.go
  keeps the CarPlay entries beside upstream's on-demand list; cherry-picks taken:
  #2486, #2487, #2469, #2461, #2412, #2449, #2463, #2473, #2306 (#2311 already in
  via the merge); left for a phone-attached pass: #2476, #2446, #2447, #2485.
- **Upstream pull requests (as of 0.7-xlipse19):** taken: the rootless jailbreak (#1381, #1442;
  `idroid-installd`/`idroid-pkgclient` built with Theos in WSL, Sileo staged by
  `scripts/build-sileo.sh`) and wireless CarPlay (#1370; Bluetooth only once a phone address is
  saved, no SBC codec, no WinPlay variant). Standing instruction: keep scanning tiann/iDroid's
  pull requests and new main commits for performance improvements, bug fixes and features that
  fit Xlipse, on every optimization pass; Xlipse stays Xclipse-only (Exynos 2200 and newer),
  so Qualcomm/Mali/PowerVR-specific work is never taken. Since 27: the Vulkan hot-path series (#1374, as
  consolidated in #1676) and #1375's texture-size work are taken gated and measured on the S24
  (above); #1341's topology replacement still repeats `kernel/cpu_topo.h`, its QoS-cache,
  create-QoS and capacity-fallback increments are taken into `cpu_topo.h` instead.
- **`/startscanning` (owner's standing order, added in 32):** whenever the owner says
  `/startscanning`, run exactly this pass, in this order: "idroid source code got updated
  again, check for new features or performance upgrades that will benifit Xlipse (making
  sure that these performance upgrades be made for Xclipse GPUs meaning anything that helps
  any GPU in anyway merge it to Xlipse and call it Xclipse exculsive in docs or whatever)
  scan iDroid's PR for any interesting features or performance code upgrades that havent
  been merged to idroid's repo so we can be first, do your best and dont stop until the
  ikernel, gpu drivers is optimized AS FUCK for xclipse gpus". In practice: fetch upstream
  and take the new commits/features that fit Xlipse, scan the open PRs for perf/feature
  work not yet merged upstream and cherry-pick or adapt what helps (GPU-path work gated to
  Xclipse as elsewhere in this file, and labelled Xclipse-exclusive in the docs where it
  ships only in Xlipse's Xclipse build), then keep optimizing ikernel and the GPU drivers
  for Xclipse until the pass stops yielding safe, verified wins — build-verify everything,
  and measure on the S24 whenever the phone is attached. In the 40 pass (Dec 17, phone
  disconnected): main fetched to `e8f8d3c0` (168 commits, `v0.10`) and all 115 open PRs
  scanned, but no full merge (cannot be device-verified blind, and upstream's post-`b8ea4818`
  GPU work sits on the December series). Taken, adapted with comments stripped: #2792
  (timer tracking), #2580 (short Mach bodies inline), #2668 (GPU socket pool cap), #2667
  (audio/touch priorities), PR #2955 (`strip_root` boundary), PR #2966 (gpu-host signal
  clamp), and metal patch 0061 backporting PR #2307's empty fetch-split skip as
  `XLIPSE_FAST_FETCH_SKIP` (1<<9, outside the default mask until measured). Left for a
  phone-attached pass: the full merge to `e8f8d3c0`, #2860/#2888, #2611, PR #2900/#2688,
  #2617/#2618, #2496, #2960, #2963, #2760/#2789. Not taken: PR #2294 (software FairPlay;
  protection bypass, and server attestation still fails without real hardware keys).
- **Phones:** more than one phone may be on adb; pass `-s SERIAL`. Never touch a phone the
  owner hasn't named, and ask before changing anything on theirs.
- **Delivery:** commit on branch `xlipse` with `-s`, then fast-forward the owner's GitHub clone;
  the owner pushes. Never commit `xlipse-backup/`, `work/` or `build/`.

## Read more when needed (progressive disclosure)

Load only the document that matches your current task:

| When your task involves… | Read |
| --- | --- |
| Android settings, user-facing text or translations | [docs/settings-and-translations.md](docs/settings-and-translations.md) |
| `kernel/` internals, file-by-file breakdown, app internals, panel/audio links, `fwprep` pipeline | [docs/architecture.md](docs/architecture.md) |
| Running on a host other than Android, adding a host backend, substrate, translator or presenter; changing a link's wire format or a kernel facility `ikernel` requires | [docs/layers.md](docs/layers.md) and [docs/contracts/](docs/contracts/) |
| Toolchains, building components, `demo.sh` staging, host-side `work/` firmware layout, `fwprep` CLI | [docs/building.md](docs/building.md) |
| `ikernel` CLI flags (`--log`, `--probe`, `--poke`, `--scratch`, etc.), `files/ikernel.args`/`.run`, `IDROID_TARGET`, `panel.py`, `prepare-data.sh`, `fwprep cache -patch-only` | [docs/development.md](docs/development.md) |
| Hardware rendering (`reims-vgpu`, `metal2vulkan`, `gpu-host`, Metal bundle), GPU build/tests/FPS benchmarks, GPU debugging | [gpu/README.md](gpu/README.md) |
| How the translator uses the Xclipse (feedback loop, XR10 blends, raster order groups), refused pipelines | [docs/gpu/README.md](docs/gpu/README.md) |
| Known user-facing bugs, the phone's requirements, the Xclipse GPU paths switch | [KNOWN-ISSUES.md](KNOWN-ISSUES.md) |
| Checking a kernel behavior against real XNU, adding an ABI test, listing a deviation | [tests/abi/README.md](tests/abi/README.md) |
| License exceptions, DCO sign-off, clean-room policy, trademark rules | [CONTRIBUTING.md](CONTRIBUTING.md), [TRADEMARKS.md](TRADEMARKS.md) |

## GPU series on the Xclipse (45 to 47)

- The December 21 series is in `gpu/patches`, upstream's files and `series` with Xlipse's own
  patches last. **Do not bisect upstream's patches alone:** the pin itself brings 300 commits, and
  the three driver paths new to the Xclipse came with it.
- Kept off on Samsung's driver, each for a reason in `XLIPSE.md` (45): pipeline libraries
  (`DriverBug::PipelineLibraries`), the feedback loop's enable as dynamic state
  (`Core::loop_static`), and, unless Faster GPU paths is on, barriers inside a rendering
  (`Core::loop_restarts`). After every pin move check `gpu-host.log` for
  `feedback_loop=true render_pass_inputs=true pipeline_libraries=false loop_static=true`.
- The S24 offers the loop's layout extension only, not its dynamic state nor local reads. Every
  December build before 46 therefore ran with `feedback_loop=false`, on render pass objects, and
  drew noise. A desktop GPU offers all three: hold such decisions to the phone's own list
  (`adb shell cmd gpu vkjson`) in a test of `floor::decide`.
- **Never let a heap image be compressed on the Xclipse** (47): iOS's heap images overlap, and one
  without the feedback loop usage draws noise. Images with their own memory may be, and are.
- Judge noise from a screen recording scanned frame by frame, never from stills, and feel from
  touch-to-frame times. The phone throttles after minutes of tests: compare runs back to back.
- Core Animation's precompiled pipelines cannot run on the Xclipse 940 (one dual-source attachment).
- `XLIPSE_STATIC_LOOP=0|1` forces the loop's form, `XLIPSE_GPU_FAST=1` the in-pass barriers.
- The splash ends at the first frame of either link after `BootStats` began, and the chime plays
  4 seconds after it (`CHIME_AFTER_LOGO_MS`, the owner's choice), once a `BootStats`.
- Comment strippers have cut `${x#y}` in shell and `#include` in tests' strings: compare with
  upstream after running one. License lines stay.
- The GPU libraries build on Windows with `RUSTC_WRAPPER=` set empty. jemalloc's own build fails
  there: once its configure has run (about ten minutes, in
  `CARGO_TARGET_DIR/.../tikv-jemalloc-sys/*/out/build`), set `LG_PAGE` to 14 in
  `jemalloc_internal_defs.h`, compile it with `build/helpers/build_jemalloc.sh DIR` and point
  `JEMALLOC_OVERRIDE` at the archive (kept in `C:\xlipse-tools\jemalloc81`). It is compiled for
  ARMv8.1, as every Xclipse phone is: without that it wants outline-atomics helpers no library
  has, and `libreims_vgpu.so` does not load.
- `build/chk/apk.py APK` lists each native library's unresolved symbols. Run it before a release.
- `metal2vulkan`'s device tests pass without drawing where `llvm-as` is missing: look for `SKIPPED`
  and run each in its own process. `build/chk/rtx.py LIST base,safe,fast` does, through the NDK's
  `llvm-as` with newer keywords translated (`C:\xlipse-tools\as`).

## Merging upstream since 48

- The base is iDroid's `416b5ad4` (v0.15.2), on the branch `xlipse49`.
- Strip the comments from the old and the new upstream trees, bring blank lines in ours in line with
  the old one, then `git merge-tree --merge-base=OLD OURS NEW`: 185 conflicts became 20. The cgo
  preamble counts as a comment to a stripper, so upstream's changes there are lost, and a blank line
  before `import "C"` cuts it off: compare `tools/fwprep/pacga_linux_arm64.go` by hand.
- After a merge, compare Xlipse's own lines (ours minus the old base) with the result, and look for
  `dev.idroid.panel.*` in the manifest's `authorities`: new providers arrive under iDroid's name.
- Tests on a PC: the Java ones with `android.jar` on the class path; the Python ones that compile C++
  in WSL, with a `c++` that runs `clang++ --driver-mode=g++`. The kernel's own need an arm64 device.
  `cputopotest` and `commpagetest` do not compile: they want upstream's `cpu_topo::Policy`.
  `test_link_numbers.py` looks for comments and always fails here.
- Measure a build over ten minutes without a break, from a cool phone (skin at 34 °C), not in short
  runs: 47 looked fine for a minute. Count gaps while something moves; rows of 100 ms gaps are the
  Clock icon's second hand. Read the `jetsam` lines in `ikernel.log` for names that come back: that is
  a loop. Turning the phone's screen off locks it, and only the owner can unlock it.
- `run-as` refuses to work when `/data/user/0` is not 771 (it was found at 777 once, not by Xlipse).

## The GPU drivers since 49

- Pins: `reims-vgpu` `54088c08`, `metal2vulkan` `9d1c797c` (branch `x49` in both, base
  `refs/xlipse/base49`). `series` holds iDroid's patches first, then Xlipse's, then pull requests.
  One commit in `metal2vulkan` is Xlipse's ("Xclipse: whole pipelines, a loop declared at the make, and
  compressed images"): on Samsung's driver no pipeline libraries, the feedback loop by layout and declared
  when a pipeline is made (`loop_static`), a pass's own pixels through input attachments, images with
  their own memory compressed and heap images never.
- `XLIPSE_GPU_FAST=1` only allows barriers inside a rendering, for drivers with
  `dynamic_rendering_local_read`: nothing on the S24. The mask (`XLIPSE_GPU_FAST_MASK`,
  `files/gpu-fast-mask`) is gone. `XLIPSE_STATIC_LOOP=0|1` still forces the loop's form.
- SBWC: `XLIPSE_SBWC=0|1` from Settings. On the S24 (Android 15) `dumpsys SurfaceFlinger` shows
  `compressed: false` with it on: the driver gives no usage for compressed buffers. The line
  `AHB usage query: compression=...` needs `--env REIMS_VGPU_LOG=warn,reims_vgpu_vulkan::rt_ahb=info`
  in `files/gpu-host.args`.
- Black for one frame, whole screen: a present answered 3 (`INVALID_ARGUMENT`, no texture over the
  surface) hid iOS's layer at once. `hide_host_layer` in `kernel/iokit.cpp` waits 100 ms of refusals.
  Count black frames in a screen recording, and ask the owner: a recording can miss them.
  `IDROID_PRESENT_RING=0` picks the older `AImageReader` path to compare with.
- Long test runs heat the S24 to 44 °C and cut its CPU to 1.25 GHz: keep them short and off the charger.
- RADV (`C:\xlipse-tools\radv`) is a driver choice for iOS, never automatic. The marker
  `files/ios-gpu-radv-trial` left from a start sends the next one back to Samsung's driver.
- On a PC the tests' path counts differ in Samsung's mode (`safe` in `build/chk/rtx.py`) and many
  compare those before the picture: make the counts print only, in a throwaway edit, to see the pixels.
- crates.io is slow here and cargo cannot resume: fetch a large crate with `curl -C -`, compare it with
  the hash in `Cargo.lock`, and put it in `~/.cargo/registry/cache`.

## Packages since 49

- iOS's `launchd` start-up cache must carry no `dev.idroid.package.` entries: 48 wrote them there and iOS
  stayed at the logo with Sileo on. Every start strips them. The environment (Irisin, RootHide or
  rootless) is installed from inside a running iOS through Settings.
- After a merge, list Xlipse's own lines that are gone (ours minus the old base, minus the result). In
  49 that found root by hand broken and the Shizuku hints missing.
