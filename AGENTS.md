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
- **GPU patches live in `gpu/patches/`,** a series per upstream source
  (`gpu/patches/NAME/NNNN-*.patch`, one change a patch). Work in `work/src/reims-vgpu` and
  `work/src/metal2vulkan` on the branch `idroid`, where each patch is a commit: a new change is
  a new commit, a change to an existing patch a `--fixup` of its commit squashed in
  (`git rebase -i --autosquash refs/idroid/base`). Then run `scripts/gpu-sources.sh save` to
  export the patches ([gpu/README.md](gpu/README.md), "The patches"). Never commit anything
  under `work/` or `build/`.
- **Android app execution model.** `app/` (package `dev.xlipse.panel`, Java classes still in
  `dev.idroid.panel`) is plain Java with no Gradle
  (`scripts/build-apk.sh`). The app itself can only execute binaries packaged as native
  libraries (`lib/arm64/lib*.so`); however, `adb shell run-as dev.xlipse.panel` can execute
  binaries placed in `files/dev/` for fast iteration without rebuilding the APK.

## Repository map

| Path | Role |
| --- | --- |
| `kernel/` | `ikernel` (C++20 static arm64 binary): traps, BSD, Mach/IPC/MIG, VM, IOKit, IOSurface, host links; `kernel/gen/` holds generated tables |
| `app/` | Android app (`dev.xlipse.panel`, plain Java + JNI, no Gradle): setup guide, boot, screen/display relay, touch, audio, IPA installer |
| `gpu/` | Hardware rendering: `gpu-host`, patches to `reims-vgpu`/`metal2vulkan`, iOS Metal bundle compat stubs, device records, GPU tests & perf scripts |
| `guest/` | iDroid code running inside iOS (arm64e, iOS SDK): HEVC encoder for screen mirroring (`guest/airplay/`), speaker audio and haptics plugin (`guest/audio/`), Camera2 capture provider (`guest/camera/`), clipboard helper (`guest/clipboard/`), IPv4 DNS bridge (`guest/dns/`), GameController HID feedback plugin (`guest/gamepad/`), IPA installer daemon (`guest/installer/`), location daemon (`guest/location/`), Maps widget snapshot adapter (`guest/maps/`), Core Motion from host sensors (`guest/panel/`), IPA share sheet and Android Files provider (`guest/share/`) |
| `tools/fwprep/` | Firmware preparation tool (Go + cgo LZFSE), built for both Android and host |
| `tools/` | `panel.py` (panel/audio client), `display-relay.c`, `gen_logo.py`, `gen_*_names.py` |
| `fw/` | Firmware analysis (`isa_census.py`) |
| `scripts/` | Build, deploy, boot, test, and symbolication scripts (`device.sh` defines `IDROID_TARGET`) |
| `tests/` | `tests/guest/` (arm64e iOS self-checking tests), `tests/abi/` (programs run on both XNU and ikernel, whose records must agree) and `tests/host/` (ikernel unit tests on device) |
| `docs/` | Developer documentation (`architecture.md`, `building.md`, `development.md`, `gpu/`) |
| `site/` | Project website ([idroid.run](https://idroid.run/)) |
| `site/` | Project website ([idroid.run](https://idroid.run/)) |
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
scripts/build-installer.sh          # IPA installer daemon -> build/guest-installer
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
  `Xlipse-<VERSION_NAME>.apk` (for example `Xlipse-0.7-xlipse27.apk`), so the owner can grab it
  without digging through `build/`. The script
  builds ikernel, fwprep, the display relay, the Java app, `libreims_vgpu.so` and `gpu-host` from
  this tree, and takes the parts that run inside iOS, iPadOS, watchOS and macOS (the Metal bundles,
  the audio drivers, the DNS helper, the camera, the clipboard app) from iDroid's v0.7.1 APK in
  `build/upstream/`, since they need Xcode 26, except the phone and iPad's Metal bundle, which is
  v0.5's: v0.7.1's made iOS laggy on the S24 (0.7-xlipse21); the share-extension assistant and the
  `idroid-sensors`/`idroid-map-snapshot` dylibs come from v0.9's APK since 33 (v0.7.1 has neither,
  and the app code since 31 expected the assistant). The bundle-to-host wire is version 3 in all, and the
  script checks it. `idroid-installd` and `idroid-pkgclient` are built here with Theos in WSL
  (jailbreak, #1442), and `jb.tar.gz` by `scripts/build-sileo.sh`.
- **Pending, start only when the owner says so:** the owner reports that iDroid v0.8 fixed the
  lag that kept the phone and iPad's Metal bundle on v0.5's. Then: take v0.8's official APK into
  `build/upstream/` (download needs the owner's OK), switch `scripts/build-xlipse.py` to take every
  guest part, the phone and iPad's Metal bundle included, from v0.8's APK, check the bundle-to-host
  wire version still matches `gpu-host`, build, test on the S24 (smooth Home Screen, GPU opened in
  `gpu-host.log`), and record it as a new release in `XLIPSE.md`, `RELEASE.md` and this file.
- **Pending Phase 2, also only when the owner says so (needs the phone attached):** rebase
  the Xlipse GPU patches onto upstream's new `metal2vulkan` pin `88dec0fc` (upstream series
  renumbered by #2029; 30 deliberately kept pin `ea3ae5c` and our series byte-identical to
  29, restoring `gpu/patches/` + `gpu/sources.lock` from HEAD after the merge auto-took
  theirs). In `work/src/reims-vgpu`/`metal2vulkan` on branch `idroid`: rebase, reapply
  metal 0042-0044 and 0051-0060 and reims 0024/0029-0035 adapted, export with
  `scripts/gpu-sources.sh save`, update `gpu/sources.lock`, build, and measure each fast
  bit on the S24 before anything becomes default. Abandon and document instead if the
  conflicts explode. In 32 the rebase was started (December 15 pins fetched, upstream's
  new series applied cleanly onto the metal pin) and aborted at our 0042's semantic
  conflicts with upstream's #1812 blend rework; work trees were restored to the proven
  applied refs. It was then completed with the S24 attached: the December series plus
  our patches grafted on (looped XR10/BGRA10 blends hand-merged, gating reapplied, 0060
  dropped as superseded) built and installed, but rendered corrupted, offset wallpaper
  tiles on the Xclipse 940 — with the fast paths off and with the v0.9 bundle alike, so
  neither our gating nor a bundle mismatch explains it: the December series (or our
  Windows-side prepare step) misrenders on this driver. The phone was restored to the
  proven ea3ae5c drivers (clean Home Screen verified by screenshot) and the work trees
  put back on the applied refs; the rebased branches (`idroid-new` in both work repos,
  plus the semantics-bump/fixup commits on top) are kept for a future bisect against a
  fixed upstream or a newer pin. Do not ship the December series on Xclipse until a
  bisect identifies the corrupting change. In 39 the bisect was started on the S24:
  pure upstream December (`13d88d6e` + its 47 metal patches, `35ae0d81` + 34 reims
  patches, no Xlipse graft) builds and boots, but the Home Screen's weather widget
  corrupts intermittently (rapid corrupt/clean flicker, heavy corruption while
  closing it), fast paths off. The Xlipse graft block is therefore cleared: the
  corruption is the December series itself, not our patches. The phone was left on
  that test build, mistaken for laggy by the owner: it has fast paths off, so never
  install a bisect build as the release. Restored after: work trees back on
  `refs/idroid/proven39`, 0.7-xlipse39 APK rebuilt (fast paths on). In 40, PR #2307's
  empty-fetch-restart skip was backported to the proven series as metal patch 0061
  (`XLIPSE_FAST_FETCH_SKIP`, 1<<9, outside the default mask until measured on the S24);
  measured clean on the S24 later on Dec 17 (mask 1023 left on the test phone: Home
  Screen, populated Weather widget open/close, Settings scroll, no corruption), shipped
  default still bits 0-7 pending a fps A/B; the December series itself remains blocked
  as above.
- **Versions:** `VERSION_NAME`/`VERSION_CODE` in `scripts/build-xlipse.py`, e.g. `0.7-xlipse26`
  and `380`; each release adds 10 to the code. Write each release in `XLIPSE.md` and
  `RELEASE.md` (English, then Chinese).
- **The Xclipse GPU:** the Xlipse patches are `metal2vulkan/0042` to `0044` (XR10 blends,
  unordered raster order groups, BGRA10_XR shader blend) and `reims-vgpu/0024` (six compile
  threads). Left out of v0.7 on purpose: Turnip and its driver order, and the Qualcomm-only
  two-subpass own inputs (#890); since 26 also PanVK (#730) and `gpu/patches/mesa`. Upstream's
  newest render paths (`metal2vulkan` 0045 to 0050, `reims-vgpu` 0025 to 0028) run only with
  `XLIPSE_GPU_FAST=1` (`metal2vulkan` 0051, `reims-vgpu` 0029,
  `metal2vulkan_runtime::xlipse_fast`), which Settings → Faster GPU paths passes to gpu-host with
  `--env`; a boot that never reaches the Home Screen turns it off (`Gpu.fastPathsThisBoot`,
  `HomeReady`). Since 27 the #1676/#1375 paths (`metal2vulkan` 0053 to 0057, `reims-vgpu` 0030 to
  0032) also run only on a Samsung Xclipse 920+ by Vulkan vendor/device/driver (`metal2vulkan`
  0052, `metal2vulkan_runtime::xlipse_fast_bit`, bits in `lib.rs`; a `files/gpu-fast-mask` number
  selects single bits for A/B tests, read by `Gpu.java` and gpu-host's size-direct gate), measured
  on the S24 in 27 (33.1 vs 26.2 fps, delivery max 82 vs 983 ms, no corruption); on by default
  since 28 (no `ios-gpu-fast-off` marker), with the same trial fallback writing that marker. #1676's `!feedback_loop`-only patches
  and #1375's metal patches never run on an Xclipse (`feedback_loop=true` in the S24 device log)
  and are not taken. Never ship a Vulkan feature path that has not run on an Xclipse turned on: fast pipeline linking (`VK_EXT_graphics_pipeline_library`, 0.5-xlipse13) passed on
  an RTX 3050 and froze the S24 to a black screen.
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
| Toolchains, building components, `demo.sh` staging, host-side `work/` firmware layout, `fwprep` CLI | [docs/building.md](docs/building.md) |
| `ikernel` CLI flags (`--log`, `--probe`, `--poke`, `--scratch`, etc.), `files/ikernel.args`/`.run`, `IDROID_TARGET`, `panel.py`, `prepare-data.sh`, `fwprep cache -patch-only` | [docs/development.md](docs/development.md) |
| Hardware rendering (`reims-vgpu`, `metal2vulkan`, `gpu-host`, Metal bundle), GPU build/tests/FPS benchmarks, GPU debugging | [gpu/README.md](gpu/README.md) |
| How the translator uses the Xclipse (feedback loop, XR10 blends, raster order groups), refused pipelines | [docs/gpu/README.md](docs/gpu/README.md) |
| Known user-facing bugs, the phone's requirements, the Xclipse GPU paths switch | [KNOWN-ISSUES.md](KNOWN-ISSUES.md) |
| Checking a kernel behavior against real XNU, adding an ABI test, listing a deviation | [tests/abi/README.md](tests/abi/README.md) |
| License exceptions, DCO sign-off, clean-room policy, trademark rules | [CONTRIBUTING.md](CONTRIBUTING.md), [TRADEMARKS.md](TRADEMARKS.md) |

## Handoff (2026-12-23): December GPU artifacts, splash, and repo state

Read this section before touching the GPU series again. The owner is handing
this work to another agent; the two open problems are (1) rendering artifacts
with the December GPU series on the Xclipse 940 and (2) a splash/chime design
the owner keeps rejecting when it changes. Everything below is verified on the
S24 unless marked untested.

### Splash and boot chime — owner-approved behavior, do not redesign blindly

The owner has approved, rejected, and re-approved several variants; do not flip
between them without asking the owner which one he wants. Current code on
`xlipse` (`8f658a15` + `f7964ee2`, plus the no-restart fix `e20efb50`):

- The robot intro (`BootAnimation`, `INTRO` 4.3 s) plays **once, in full**. It
  must not restart mid-animation: the splash only starts after a boot is
  observed (`stats != null`), and its state resets only on a genuinely new
  boot (`stats != boot` in `PanelView.observe`), never on a reconnect within
  one boot (`e20efb50` fixed a visible cut-and-replay).
- After the intro the robot's last pose holds (no logo of the splash's own is
  drawn). When iOS submits its first frame (`up(now)`), the splash fades
  (500 ms) to the Apple logo **iOS itself** draws — this is commits
  `70a49e2d`/`9a953417` from Dec 19–20, the design the owner originally
  praised.
- The boot chime plays **1 s after that hand-off** (`BootChime.play` on a
  background thread; owner changed 2 s → 1 s in `f7964ee2`, already built into
  the installed test APKs).

History the owner reacted to, so the same mistakes are not repeated:
`0d18a385` added a standing drawn logo after the intro (needed because iOS's
first frame can take ~15–25 s). Standing alone at 216 px that shape reads as a
crescent, not an Apple, and the owner rejected it ("DO NOT RECREATE THE APPLE
LOGO") — but with it removed he also complained the logo "appears too fucking
late". If the splash is reopened, ask him to pick: (A) current hand-off to
iOS's logo, or (B) `0d18a385`'s standing logo (fix its shape first). Never
guess.

Chime verification: capture live with `adb -s RFCY80E9SSZ logcat -s iDroid:*`
(the buffer rotates fast; a later `-d` usually shows nothing). Healthy boot:
exactly one `splash start`, then `boot chime` + `boot chime: mp3` (or
`synth`), and `AudioTrack ... 177152 frames delivered`. The mp3 plays and
delivers on every captured boot; when the owner reports no chime, check media
volume/focus before changing code. `BootChime` never blocks the main thread.

### December GPU artifacts — what is proven

Artifact signature: mid-animation (App Store content loading/dragging,
Weather widget open/close) a large rectangle of dense multicolor noise with
smeared cyan text — looks like an uninitialized or wrongly-synchronized
surface — while settled frames can be clean. Sample:
`build/helpers/mid2.png`.

Proven on the S24:

- Stable `Xlipse-0.11-xlipse44.apk` (pre-merge tree, proven 43-series libs)
  is artifact-free but slower. It is the fallback ship build.
- Control `Xlipse-dec-control43.apk` (current merged tree + pre-port
  gpu-host + proven 43 libs): **clean**. Control `Xlipse-dec-controlB.apk`
  (same, but current gpu-host with the present-signal port `35997669`):
  **clean**. So the merged kernel/app and the present-signal port are
  exonerated; the December GPU series (metal and/or reims December pins +
  patches) alone is the source. The December series is intact in
  `gpu/patches/` on `xlipse` (102 metal / 59 reims patches, pins
  `e57bd01c` / `e343e4c1` in `gpu/sources.lock`) — it was never removed.
- Device line measured on the S24 (`files/gpu-host.log`, also needs
  `XLIPSE_GPU_FAST=1` to print): `vendor_id=0x144d device_id=0x02600200
  feedback_loop=true tile_image_color_read=false raster_order=false
  adreno_two_subpasses=false xclipse=true`. Consequence: tile-image and
  own-inputs/two-subpass paths never run here; in-place reads use the bare
  feedback loop without rasterization order.

Diagnostic rounds already tested by the owner and still dirty (exonerated):
rounds 9–16 (barrier narrowing, copied-buffer skip cluster, PRs
#3689/#3822/#3894, v0.9 bundle, render-area hint, fetch/discard knobs, frame
pacing, jemalloc, shadow reuse `e0455c9e1`, heap-alias trio); round 17
Memoryless MSAA discard (`e9958c6d2`); round 18 CLEAR/DontCare-from-UNDEFINED
cluster; round 19 transient allocation + shadow mip reuse; round 20 SYNC_FD
completion cluster (patch 34 gated by `XLIPSE_NO_SYNC_FD`, 51/60 reverted)
plus heap-flush narrowing (`67025458a`) and reims escaped-import narrowing
(`deeeb8ed2`); round 21a reims XR10 IOSurface alpha (`2224dd3ca`); round 22
metal patch 35 unordered XR10/BGR10_XR shader blends (semantic gate
`XLIPSE_ORDERED_BLEND_ONLY` in lowering + link); round 23 reims swapchain
INPUT_ATTACHMENT omission (`730e14d06`).

### Bisect state — where the hunt stands

- Coherent Dec-14 upstream state from iDroid `ca89efbe` (metal pin
  `88dec0fc` + its 36 patches; reims at the proven pin `abc5591f` + prepare +
  28 patches) is **dirty** (`Xlipse-dec-bisect88.apk`). With reims held at the
  proven pin, the culprit is in metal's Dec 7→14 changes. One caveat: that
  build cherry-picks reims `9b5c5bf43` (`heap_texture_size` export) because
  current gpu-host links it; assumed innocuous, revisit if the bisect stalls.
- Truncating the metal series at patch 18 does not compile (proven reims
  calls metal APIs added by later patches: `is_non_coherent_import`,
  `host_writes_done`, `announce_host_writes`, `render_area_hint`). Bisect by
  reverting/gating one patch at a time on the full Dec-14 tree instead.
- **Immediate next step:** patch 35 (dec88 chain[34] `3f3a8cf23`, "Transition
  full-extent 2D color Clear attachments from UNDEFINED") is reverted on
  `work/src/metal2vulkan` branch `dec88`; `Xlipse-dec-bisect88-no35.apk` was
  built and installed on the phone, but the owner has **not yet reported**
  its result. Ask/test that build before building anything new.
- Remaining Dec 7→14 metal candidates (dec88 numbering) after that: 34
  renderArea narrowing, 32 memoryless colour-scratch store omission, 3
  clear-begins-cleared, 4/5 in-place-read barrier changes, 8/9
  extended-range clear-to-zero and XR10 alpha-plane fetch, 17 uncovered
  XR10/BGR10 shader blends, 11 triangle-split fetch, 24 Shared-copy
  announcement coherence, 6 own-inputs load subpass. Keep patch 36
  (fingerprint/SEMANTICS refresh) with any behavior change. If the whole
  Dec 7→14 range is exonerated, re-examine the caveat above and the Dec
  15→21 metal patches, especially 0068–0076 and 0090/0095–0097 (XR10/BGRA10
  feedback-loop blends; note 0095–0097 postdate the dirty Dec-15 pin test,
  so they cannot be the sole origin).
- Also noted, not yet tried: upstream reims `99906e1dc` (Dec 22, after our
  pin) "Bring a short Managed buffer whole where the GPU wrote nothing of
  it" — a real copy-visibility fix, different signature; consider taking it
  with the December series once artifacts are resolved.

Once a round is clean on the S24: fold the minimal fix/gate into the
exported December 21 series (`scripts/gpu-sources.sh save` from the work
trees on branch `idroid`), rebuild, bump `VERSION_NAME`/`VERSION_CODE`
(+10), record in `XLIPSE.md`/`RELEASE.md`/this file, copy the APK raw to
`C:\Users\asser\OneDrive\Desktop\Android projects\Xlipse-<VERSION>.apk`.
If the owner gives up on December, ship the controlB configuration (current
merged tree + proven 43 libs) as the release instead. Never ship a December
build as the release while artifacts remain.

### Repo and machine state at handoff

- Main repo: branch `xlipse` at `f7964ee2` (clean except untracked `.idea/`).
  Branch `dec88host` = `8f658a15` + `78647b20` (gpu-host present revert) —
  use it only for builds against Dec-7-pinned reims; cherry-pick `f7964ee2`
  onto it if rebuilding older-pin tests.
- `work/src/metal2vulkan`: branch `dec88` at `88f2dd4ab` (Dec-14 series +
  patch-35 revert), `refs/idroid/applied` = HEAD. `dec21`/`idroid` =
  `24d288fa0` (pure December 21 + grafts); `control43` =
  `refs/idroid/proven43` (`e5a4fdb7`); diagnostic branches
  `dec21-round17/18/19/20/22` exist.
- `work/src/reims-vgpu`: branch `dec88` at `95acdc107` (prepared Dec-7 pin +
  28 patches + `heap_texture_size` export), `refs/idroid/applied` = HEAD.
  `idroid`/`dec21` = `035281a8b`; proven 43 = `backup-32` (`95e312d07`).
  `build/wsl-gpu/` holds the last-built (bisect88-no35) libs;
  `build/wsl-gpu-control/` holds the proven 43 libs.
- Phone `RFCY80E9SSZ` (SM-S921B): last installed
  `Xlipse-dec-bisect88-no35.apk`, `files/gpu-host.args` cleared (no knobs).
  It disconnects from adb frequently — check `adb devices` before every
  command and always pass `-s RFCY80E9SSZ`. The owner does all phone taps;
  do not tap anything on the phone. Knobs go through
  `files/gpu-host.args` (`python build/helpers/push_knob.py NAME=VALUE`).
- WSL: `.wslconfig` is temporarily 6 GB (host had ~7 GB free; the original
  12 GB is saved as `.wslconfig.bak-xlipse` — restore it when RAM allows).
  Build GPU libs with `build/helpers/wsl_build.sh` and `CARGO_BUILD_JOBS=5`;
  prior build logs are in WSL `~/round*_build.log`.
- Standard diagnostic build: copy+strip WSL libs into `build/wsl-gpu/`,
  update both `refs/idroid/applied`, then
  `$env:PATH = "C:\Program Files\Git\usr\bin;" + (Split-Path (Get-Command make).Source) + ";" + $env:PATH`,
  `$env:XLIPSE_PREBUILT_GPU = "<repo>\build\wsl-gpu"`,
  `$env:CARGO_TARGET_DIR = "C:\xlipse-target"`, `python scripts/build-xlipse.py`,
  copy `build/xlipse/xlipse.apk` to the drop folder as `Xlipse-dec-<round>.apk`,
  verify the APK's `.so` hashes match `build/wsl-gpu/`.
- Still owed regardless: Mac/Theos rebuilds of the AirPlay encoder and
  location guest binaries (merged source, old binaries packaged); release
  records in `XLIPSE.md`/`RELEASE.md` for the December landing; fetch
  upstream main (Dec 22 commits past `2ec513e1`/`1b53efd8` exist, incl. two
  new GPU patches `b39c8ec7`/`24a1b5a5` on the same pins — take only after
  the artifact hunt concludes).
