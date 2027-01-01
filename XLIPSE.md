# Xlipse: iDroid v0.7 for Exynos phones with an Xclipse GPU

Xlipse is iDroid's main branch after v0.5, changed for Samsung Exynos chips with an AMD-based
Xclipse GPU (Exynos 2200, 2400/2400e, 2500, 2600); 0.5-xlipse10 has iDroid up to bb5e85d (v0.6); 0.7-xlipse15 and later have iDroid v0.7 (v0.7.1 from 0.7-xlipse18 on). On any
other phone it does not start: it shows what it needs and stops. It installs as its own app (`dev.xlipse.panel`, named "Xlipse"), next to the
official iDroid, because the trademark rules (TRADEMARKS.md) require a changed build to use its own
name, package and icon. Every v0.5 feature (sound, haptics, motion sensors, ring switch, Back to
Home) is kept; iOS's camera is a switch in Settings, off at first (below).

## Why v0.5 lags and freezes on Exynos, and what changed

An S24 (Exynos 2400) log of v0.5: at boot `cameracaptured` makes 300 to 700 compute pipelines a
second for about 15 s (about 4,600, all accepted, none drawn), while backboardd waits up to 2 s for
its own pipelines; the screen gets 1 to 16 frames a second. Keeping the camera daemon off the GPU
is no fix in v0.5: with the camera provider installed, that crash-loops it.

| Change | Source | Why |
| --- | --- | --- |
| iOS camera off at first, a switch in Settings ("iOS camera") | here | With the camera provider, cameracaptured's start floods the GPU (above); an S24 log of Xlipse 0.5-xclipse2 still had backboardd and the wallpaper waiting 17 s. Off, the provider and the camera profile are undone at the next boot (GuestFiles.cameraOff) and cameracaptured stays off the GPU, as on a phone with no camera. |
| big.LITTLE topology and Darwin QoS mapped to nice levels and P/E cores | PR #512 (as of 750572f) | iOS's background work (the camera daemon's warm-up) goes to the efficiency cores at low priority; its interactive threads (backboardd, SpringBoard) to the performance cores. |
| gpu-host: the camera daemon's connection runs at nice 10 | here | Its submits yield to the window server's. |
| gpu-host: ADPF session for the service and present threads | here (narrower than PR #513) | Present times are reported against a 120 Hz frame, so clocks rise while frames are late. |
| Display link: ADPF session, hints on touch and after idle | here (from PR #513's app part) | The touch hint never blocks the UI thread. |
| Unused wallpaper (poster) extensions pruned again; the chosen one is kept | PR #509 (as of d15bfc3) | Fewer processes at boot on 8 GB phones. |
| Haptics: a beat over a vibration plays as a tap, and the vibration goes on after it (HapticDetector) | here | Music Haptics plays beats over a soft texture with no silence between them. v0.5 took it all as one vibration, the beats only raising its strength for 30 ms, so the music's rhythm was lost after the first tap. Checked on synthetic waveforms: one tap a beat, and no taps from two vibrations beating against each other. |
| Haptics: a vibration's strength as felt (square root), and no restart of the motor for a small change (Haptics) | here | At its own fraction of the motor's force a soft texture (8% of full) could not be felt. |
| Haptics: `haptic.log`, one line per actuator session (records, gaps, taps, vibrations, player), in the shared logs | here | The app's logcat is gone by the time logs are shared. |
| "iOS frame rate" switch in Settings: Fastest (as v0.5) or Steady 60 | here | An S24 log of 0.5-xclipse3: at 120 Hz backboardd's heaviest scenes take 60 to 80% of the GPU and come at 80 to 100 frames a second, unevenly. Steady 60 is iOS as on a 60 Hz phone (no `--refresh`): even frames, half the GPU's work, less heat. |

The long stalls in that log (1 to 6 frames a second for up to 20 s, the GPU idle) are pipeline
compiles of a screen's first visit, inside the unchanged GPU library. Its compiled pipelines are
kept under `files/gpu/.cache` across boots and updates, so a screen's second visit does not wait
for them again. Video in Safari still fails (videocodecd faults, and two-plane render targets are
not translated): as in v0.5.

Not taken: PR #508 (guest jetsam). In 0.5-xclipse2 it shed the wallpaper and widget extensions at
11% free memory, a usual level on an 8 GB phone running iOS, so the Home Screen had none. iDroid
merged it later; 0.5-xclipse6 turns it off again (below).

## 0.5-xclipse5

An S24 log of 0.5-xclipse4 (Steady 60): while an app opens or closes, backboardd makes 20 to 25 render
pipelines a second, and its submits wait 590 ms of every second for them, so frames drop from about
35 to about 11 a second.

| Change | Source | Why |
| --- | --- | --- |
| The GPU library (`libreims_vgpu.so`) and its compile helper are built here, from the revisions in `gpu/sources.lock` and `gpu/patches` | here | The fixes below are in the library, which v0.5's APK has without them. |
| The library's compile pool has six threads, not four | here (`reims-vgpu/0017`) | Pipelines of an app opening are compiled in parallel on the Exynos 2400's ten cores. |
| No process's compiles take the pool's last thread | PR #617 (`reims-vgpu/0016`) | An app's pipelines no longer hold up backboardd's. |
| Android: a compute pipeline's Vulkan object is made at its first dispatch | PR #600 (`reims-vgpu/0015`) | iOS asks for many it never runs. |
| WebKit's two-plane (XR10) blends run without ordered attachment reads | PR #598 (`metal2vulkan/0023`) | Safari's GPU process aborted when the pipeline was refused. |
| R10/RG10 packed formats compile; YCbCr 4:2:0 surfaces are read as their two planes | PR #556 (`metal2vulkan/0024`, `0025`, `reims-vgpu/0014`) | Render pipelines refused before, in Safari among others. |
| gpu-host: passes on the surface-order and commit-order features, and offers to keep every surface in place (no fallback copies) where surfaces are in place | PR #587 (gpu-host part) | On GPUs that need 256-byte rows for linear textures, as Xclipse does, Safari's page tiles fell back to copies and came out empty or black. |
| `link()` of a network cache file falls back to a copy where Android refuses the hard link | PR #582 | CFNetwork's and WebKit's cache. |
| Haptics: each event is played on its own thread, as late as the sound is (the audio output's latency, at most 250 ms) while music plays | here | The taps came before the beats they belong to. |
| Haptics: a quiet session is raised after its first 200 ms so its strongest event is at 90% of the motor (at most eight times); a vibration under beats is held to 60%; the softest amplitude is 56 of 255 | here | Music Haptics' sample was too quiet for the motor to play anything you could feel. |
| Haptics: a beat over a vibration is a short bump in one waveform, not a stop and a new tap | here | No gaps in the texture between beats. |
| Haptics: `haptic.log` describes the motor (resonance, primitives) and each session's strength and timing; the first 10 s of a session is saved as `haptic-capture.wav` in the shared logs | here | To tune against what iOS actually sends. |
| "Install IPA" in Settings opens the file picker | PR #558 | Installs an unencrypted IPA with the existing installer. |
| The shared logs list the GPU's pipeline cache folder | here | To see whether compiled pipelines survive a reboot. |

The first boot after updating to this build compiles every pipeline again: the patches change the
cache's version. Signing in with an Apple ID and installing from the App Store are not supported:
they need Apple's device attestation and FairPlay decryption.

There are no comments in the source files. The only `#` and `//` lines left are SPDX license lines,
the MIT notice in `tools/fwprep/aea`, generated files' provenance and "DO NOT EDIT" lines, and the
`# /// script` metadata blocks that `uv run` reads. Each file was checked against its earlier version:

| Files | Check |
| --- | --- |
| C, C++, Objective-C, assembly, Metal | clang's raw tokens, including where lines start |
| Java | class files compiled with `-g:none` |
| Go | `go/scanner` tokens, plus `gofmt` |
| Python | AST |
| Shell | bash's own parse |
| JS | acorn tokens |
| XML | C14N |
| YAML | the loaded data |

In the APK, every native library apart from `libikernel.so` and `libfwprep.so` is byte for byte the
same. Those two differ only in line numbers, and `libikernel.so` is identical with its debug sections
set aside. Merging upstream changes into files without comments conflicts more often.

gpu-host is built here from v0.5's source and linked against the GPU library built here. The Metal
bundle and the iOS-side pieces (audio, camera, installer, DNS) come unchanged from the official v0.5
APK (its sha256 is checked).

## 0.5-xclipse6

iDroid's main branch had 61 commits after v0.5 (up to 1f5169e). They are merged, with the changes
above on top. gpu-host is now built from the merged source.

| Change | Source | Why |
| --- | --- | --- |
| Merged GPU and speed work: the kernel's lock fast path; Android buffers returned with their release fences; one framebuffer power state for all guest processes; ADPF hint sessions and P-core placement (replacing the narrower version here); refused pipeline creates answered from gpu-host's 30-second cache; the XR10 mask blend; the GPU patch series' copy, texture and descriptor fixes | #828, #292, #298, #513, #510, #598 and #799, #745, #541, #374, #660, #770 | Performance and GPU fixes since v0.5. |
| Also merged: the device choice (iPhone, iPad, Watch; Mac is an experiment, drawn on the CPU here because v0.5's APK has no Mac GPU bundle), picture-in-picture, Focus and Live Activities, boot milestones and frame activity in Settings, the auto-rotate lock, and light haptics that can be felt | #834, #404, #431, #631, #623, #636, #831, #724 | Haptic strength now follows #724's curve (`0.3 + 0.7 * sqrt(strength)`, softest 77 of 255), not this build's own. |
| Guest jetsam (#508) off again | here | As in 0.5-xclipse2: it sheds the wallpaper and widgets at the free memory an 8 GB phone running iOS usually has. |
| Safari: a blend that Vulkan's fixed-function blending can't do on an `RGB10A8_2P_XR10` or `BGR10_XR` target runs in the fragment shader, which reads the target through the attachment feedback loop | here (`metal2vulkan/0035`) | Xclipse has the feedback loop but not the ordered attachment reads this blend needed. So WebKit's pipeline was refused (`fixed_frag_lph_cph` in an S24 log of 0.5-xclipse4), its GPU process quit, and the page went blank. Shapes that overlap within one draw may blend in a different order than on an iPhone. |
| "Xclipse GPU paths (experimental)" switch in Settings, off at first | here | On, iOS starts with Core Animation's precompiled pipelines and SwiftUI's RenderBox on the GPU. iDroid keeps both off because their shaders read the framebuffer in place, which needs the attachment feedback loop; the Xclipse has it. |
| Other GPUs' driver libraries are left out of the APK | here (`build-xlipse.py`) | They do not run on the Xclipse; the APK is smaller. |
| `display.c` builds with NDK r27, whose header lacks API 36's buffer release callback type | here (`build-xlipse.py`) | #292 uses it. On Android 15 the older path runs. |

The first boot after updating compiles every pipeline again, because the translator's cache version
changed. The iOS-side pieces still come from the v0.5 APK because they need Apple's SDK to build. So
iDroid's newer guest code is not in them: the flashlight bridge (#167), libc DNS answers (#701), and
install progress (#761, #759). IPAs still install, but their entries in Settings stay "waiting".

## 0.5-xclipse7

The logs of an S24 boot with the Xclipse GPU paths on: backboardd made Core Animation's precompiled
`inplace_copy_lph` (vertex `std_vert1_lph`, fragment `inplace_copy_lph`, on the formats
`RGB10A8_2P_XR10`, `RGBA16Float` and `R32Float`). The translator refused it ("the translator refused
the feature RasterOrderGroups, needing FragmentShaderPixelInterlock"), backboardd aborted with
"Metal failed to build render pipeline", and iOS restarted it five times.

| Change | Source | Why |
| --- | --- | --- |
| A fragment function in a raster order group runs without the pixel interlock where the GPU has none, noted as an unordered fetch | here (`metal2vulkan/0038`) | The Xclipse has no `VK_EXT_fragment_shader_interlock`. `inplace_copy_lph` puts its attachments in a group; a copy's fragments do not overlap, so it draws as Metal does. |
| With the Xclipse GPU paths on, the second refused backboardd pipeline in a boot turns the switch off, shows a notice and restarts iOS | here | iOS kept restarting with the switch on, and only turning it off by hand helped. |
| The previous boot's `ikernel.log` and `gpu-host.log` are kept as `*.prev.log` and shared with the logs | here | The app deleted the failed boot's logs when it booted again. |
| Xlipse starts only on a Samsung chip whose GL renderer is an Xclipse: the launcher, the Settings shortcut and a shared IPA all check | here | A scripted setup got past the setup guide's check. |
| The GPU host always runs on Samsung's own driver: the Turnip driver choice, `gpu-host --driver`, its loader and their build are gone | here | They never ran on the Xclipse. |
| Merged iDroid up to ac18456: a tighter ADPF target with a boost on the first frame after idle (iDroid #827), the guest paced at the rate the display allows (#352), the frame hint's thread cap (#817), the iPhone's interface size and scale in Settings (#634), quick actions (#496), two-plane render targets (#838), photoanalysisd on demand (#721), the exit summary (#637) | iDroid | Steady 60 now caps the rate the display allows, which follows Android's peak refresh rate setting. |
| The update check reads MavrikSB/Xlipse's releases and compares the whole version | here | It offered iDroid's releases, and `0.5-xclipse7` read as `0.5`. |
| The clipboard row in Settings shows only when the APK carries iDroid's Clip helper | here | v0.5's iOS pieces have no helper, so the row could only fail. |

`metal2vulkan/0037` is the XR10 shader blend of 0.5-xclipse6, renumbered after iDroid's 0035 and
0036. The first boot after updating compiles every pipeline again: the translator's cache version
changed.

## 0.5-xclipse8

The logs of an S24 boot of 0.5-xclipse7 with the Xclipse GPU paths on: `inplace_copy_lph` now
made, backboardd made Core Animation's precompiled `buffer_image_blit_frag_lph` next, which writes
two color attachments into a pass whose first is `BGRA10_XR`. The translator refused it ("the
translator refused the feature DualSourceBlending, needing MaxFragmentDualSrcAttachments 2,
available 1"), backboardd aborted twice, and 0.5-xclipse7's safety net turned the switch off and
booted iOS on the safe paths.

| Change | Source | Why |
| --- | --- | --- |
| A `BGRA10_XR` attachment whose blend needs a second output blends in the fragment shader through the attachment feedback loop when the function writes more attachments than the GPU's dual-source limit | here (`metal2vulkan/0039`) | The Xclipse 940 gives dual-source blending to one attachment. A function writing one attachment keeps the fixed-function blend. |

The first boot after updating compiles every pipeline again: the translator's cache version
changed.

## 0.5-xclipse9

The logs of an S24 boot of 0.5-xclipse8 with the Xclipse GPU paths on reached the home screen.
backboardd took 400 to 800 ms of the GPU's time a second for 20 to 35 frames, a median of 23 ms
from swap to picture: the GPU bounds the frame rate, at 390 points by 3, 1170 by 2532 pixels, on
a panel 1080 wide.

| Change | Source | Why |
| --- | --- | --- |
| Merged iDroid up to bb5e85d: IOSurface aligns the rows and plane offsets it works out to the GPU host's 256 bytes (iDroid #894), the settings and the guide on one design system (#893), POSIX signal delivery fixes (#843) | iDroid | A surface whose rows the host's GPU cannot take in place is copied. |
| gpu-host starts the display relay again, up to five times, when a signal kills it | here | It sent every later frame the panel link's way, the slow one, until iOS restarted. |

Left out of the merge: iDroid #890, a two-subpass patch for Qualcomm's driver alone.

## 0.5-xlipse10

From this build the version reads `0.5-xlipseN`, after the app's name; the update check compares
only the numbers, so 0.5-xclipse9 still finds it.

In the same logs backboardd posts about 10 render passes, 150 draws and 3 compute dispatches a
frame, and its frames wait on the GPU for most of every second. Most of those passes are iOS's
backdrop blurs and glass, copied, blurred and drawn again on each frame they show, at 1170 by
2532 pixels for a panel 1080 wide that SurfaceFlinger then scales down.

| Change | Source | Why |
| --- | --- | --- |
| "iOS effects" in Settings, Light at first: iOS's own Reduce Transparency and Reduce Motion, given as managed preferences as the 8-bit framebuffer is | here | Blurs and glass become flat tints, and zooms and parallax become fades: the backdrop passes, the heaviest work backboardd posts, are not drawn. Full gives iOS its own Accessibility settings back. |
| (until 0.7-xlipse22, which makes 390 points the default everywhere) On a panel narrower than 1170 pixels, the phone display's zoom is at first the widest that fits at 3×: 346 points, 1038 by 2244, on a 1080-wide panel | here | 21% fewer pixels in every pass, and no downscale in SurfaceFlinger. A zoom chosen in Settings stays as chosen. |
| "iOS frame rate" is Steady 60 at first | here | Even frames and half the GPU's work; Fastest stays in Settings. |

## 0.5-xlipse11

An S24 log of 0.5-xlipse10: with glass and blurs off, backboardd's GPU time fell from 450 to 800 ms
a second to 220 to 410, and the median from swap to picture from 20 to 45 ms to 13 to 15; after
start the window server came at 27 to 55 frames a second. Its frames were still 1170 by 2532: a
zoom chosen in Settings before stays as chosen.

| Change | Source | Why |
| --- | --- | --- |
| "iOS effects" is two switches: "Liquid Glass", on at first, and "Motion", Full at first | here | Light at first took iOS 27's look away. Off, Liquid Glass is iOS's Reduce Transparency, and Reduced motion its Reduce Motion, each a managed preference on its own. |
| Haptics: a tap of low sharpness plays the motor's low tick, and a strong one a click and a low tick; a sharp one stays a tick or a click | here | iOS gives every tap a sharpness, which the detector reads from the waveform's pitch; every tap was a click or a tick. |

## 0.5-xlipse12

Fitting backboardd's GPU time a second against what it posted, over 204 one-second samples of
four S24 logs (R² 0.72 to 0.79): each render pass costs about 0.8 ms of the GPU's time beside
its draws, about half of all of it; each draw 0.04 ms, about a third. A pass's own cost that
large is memory traffic over its whole surface, which the library's counts of surface copies
and shapes show, but which it writes only as gpu-host ends.

| Change | Source | Why |
| --- | --- | --- |
| gpu-host, with `-v` as the app runs it, has the library write its counts every 10 s (`rvg_write_counts`): surface copies and their bytes, the shapes' copies, the GPU's time a frame and the CPU time of its threads by role | here | A log then shows where a pass's time goes. |

## 0.5-xlipse13 and 0.5-xlipse14

0.5-xlipse13 added Settings → Fast pipeline linking: metal2vulkan linked render pipelines from
graphics pipeline libraries (`VK_EXT_graphics_pipeline_library`) to cut the driver's pipeline
creates. It passed the runtime's device tests on an RTX 3050, but on the S24 (Xclipse 940) it
froze the phone to a black screen. 0.5-xlipse14 removes it whole: the switch, its strings and
both GPU patches. The setting's file a 0.5-xlipse13 left behind (`ios-fast-link`) is read by
nothing now.

## 0.7-xlipse15

iDroid v0.7 merged in. The parts of it that make iOS faster on the Xclipse:

| Change | From | Why |
| --- | --- | --- |
| A padded texture's copy syncs only the rows it uses | PR #1194 | Fewer whole-buffer syncs per frame. |
| A copied buffer's uses are tracked in runs of sync chunks | `reims-vgpu/0021` | Less of a buffer is synced and copied in for each command buffer. |
| Page reclamation is off the queue's completion lock; texture sizes are found faster | PRs #1039, #1028 | The GPU host's queue waits less. |
| Frame-critical threads stay ahead in the hint session, capped at the platform's threads | PRs #1176, #1047 | The S24 keeps the display and render threads on fast cores. |
| kevent and IPC take their locks less; sysctl names are found faster; `mach_absolute_time` has an assembly fast path | PRs #1251, #1247 | Less time in ikernel for every process. |
| Refresh rate: Auto, 60 Hz or 30 Hz | PR #1288 | Replaces Xlipse's Steady 60 switch; 60 Hz at first, as Steady 60 was, and Auto where "Fastest" was chosen. |

Also new from v0.7: iOS follows Android's languages, region, clock and appearance; a floating
button for the guest quick actions; recent iOS crash reports in Settings; an option that keeps
Android's navigation bar shown; Camera frames packed in fewer passes; fileports, `pidfd` and NECP
in ikernel.

Kept as Xlipse had them: the Xclipse-only start, Liquid Glass and full Motion at first, the
XR10 shader blends and unordered raster order groups (`metal2vulkan/0042` to `0044`), the six
compile threads (`reims-vgpu/0024`), the P/E-core QoS mapping (#512) and no guest jetsam (#508:
`memorystatus_level` answers 80 as before). Left out: Turnip and its GPU driver order (Qualcomm),
the two-subpass own inputs for single-colour passes (#890, Qualcomm's driver alone), and the
notes for other GPUs.

The parts that run inside iOS (the Metal bundle, the audio driver, the installer and DNS daemons)
still come from iDroid's v0.5 APK: they are built with Xcode. The wire between the bundle and the
host is unchanged, so they work with v0.7's host. Two v0.7 fixes live in the bundle and are not
here: landscape backdrops (#976) and screen recording's IOSurface listeners (#1326). The network
check (#1025) needs v0.7's installer daemon, so its Settings row is hidden. macOS draws on the CPU:
v0.5's APK has no Mac bundle.

## 0.7-xlipse16 and 0.7-xlipse17

After 0.7-xlipse15 iOS came up with no Metal device: a dark screen, red icons and no wallpaper.
iDroid v0.7 (#887) made ikernel answer `access()` from the guest's owner and mode bits, as XNU
does. The app wrote the Metal bundle and the audio driver with Android's default mode (0600 files,
0700 folders), and a file under `/System` is root's in iOS, so backboardd (user mobile) was told
it may not read `reims-graphics.bundle` and Metal gave up. 0.7-xlipse17 installs them readable by
every user (0644 or 0755, folders 0755), as on an iPhone, and puts right the files an earlier
version left, at the next start.

0.7-xlipse16 also sent swaps with no event to wait on back to the CPU's panel, as 0.5-xlipse14
did, instead of the GPU host's display link (PR #1228), which refused them on the S24 when iOS
drew on the CPU. That stays. The host's side of #1228 stays too: it answers a refused present at
once instead of after 50 ms.

## 0.7-xlipse18

iDroid v0.7 keeps iOS running in a foreground service while the app is in the background
(#649), and the service kept it running after the app was closed too. Now iOS shuts down when
Xlipse is swiped away from Recents (`BackgroundService.onTaskRemoved`) or its screen is finished
for good (`MainActivity.onDestroy`, not when it is only recreated). Switching to another app
still leaves iOS running.

## 0.7-xlipse19

Two upstream pull requests merged, comments stripped from both.

**Rootless jailbreak** (iDroid #1381 and #1442, tqmane). The Procursus rootless bootstrap
(`bootstraps/1900`, sha256
`8354c3aa1ecdad8ebc47d9a76dfca6f830a2b757278068bd33b98bf1d638a9cb`) and Sileo 2.5.1 (sha256
`8e3c90e5a7d32f4ca207a0ac30d3cfa8a13dca86a2b4e11cb3f9e5c68d7bc97a`) are packed by
`scripts/build-sileo.sh` into `build/guest-sileo/jb.tar.gz` and unpacked into `/var/jb` at the
first start. `idroid-installd` gains a scoped package service and `idroid-pkgclient` is Sileo's
`giveMeRoot`. The kernel learns `LOCAL_PEERPID`, shebang scripts, the Darwin `utimes` layout and
SpringBoard Safe Mode. Tweak injection stays off unless `/private/var/idroid/tweaks-enabled`
exists. The two daemons are built from `guest/installer` with Theos in WSL (clang 11,
iPhoneOS 16.5 SDK, `ldid` with `entitlements.plist`) and replace the v0.5 APK's
`idroid-installd`; `build-xlipse.py` refuses to build without them. Xlipse's process table keeps
no `mem_level` (no jetsam), so only Safe Mode's fields were taken from #1442 there.

**Wireless CarPlay** (iDroid #1370). Virtual Bluetooth (HCI, GATT, RFCOMM, iAP2), Wi-Fi
interfaces for the car network, an H.264 bridge from iOS's screen encoder to Android's hardware
encoder (`libidroidavc.so`), USB voice, display scaling and CarPlay touch, and a shared-cache
patch for the screen encoder that checks every patched range's digest before writing any. Upstream
turns the Bluetooth controller on for every Android 12+ phone; Xlipse turns it on only when a phone
address is saved in Settings → Wireless CarPlay (`BluetoothLink.enabled`), so a phone without
CarPlay boots as in 18. Its screens were Chinese only and are English now. Left out: the SBC codec
(`libidroidsbc.so`, needs BlueZ's sbc source; Bluetooth music then stays off), the WinPlay
variant, and the bundle patch `reims-vgpu/0022` (iOS-side, needs Xcode). Upstream tested CarPlay
with WinPlay on Windows only, never a car.

The GPU host now reports CPU and GPU frame times to Android's performance hint
(`APerformanceHint_reportActualWorkDuration2`), falling back to the total time where the phone
lacks it. No Vulkan path changed.

## 0.7-xlipse20

macOS had no Metal device in Xlipse: the Apple-side parts came from iDroid v0.5, which has no
`assets/gpu-mac`, `assets/audio-mac` or `assets/daemons-mac`, and `Gpu.start` returns no GPU
options for a Mac without its bundle. They need Xcode 26's SDK (Metal 4) to build, which Theos'
iPhoneOS 16.5 and MacOSX 13.3 SDKs are not (205 errors), so `build-xlipse.py` now takes them, and
the watch's bundle, from the iDroid v0.7.1 release APK (sha256
`3efc60c073416c7b2c94468dd976b61822ce7494e96ad98542eaa8526798588c`), checking that both bundles
speak the host's wire. The phone's and iPad's bundle stays v0.5's, the one tested on the S24.
Eventless swaps still go to the CPU panel (0.7-xlipse16), as macOS had them when it first reached
the desktop upstream (#431); #1228's GPU route for WindowServer stays out until it runs on an
Xclipse.

## 0.7-xlipse21

Every part that runs inside Apple's systems now comes from the iDroid v0.7.1 release, not v0.5:
Xlipse runs v0.7.1's kernel, and v0.5's parts behind it were the cause of known issues. v0.5's
`idroid-dns` predates #701, so libc's `getaddrinfo` (libcurl, game engines) had no resolver; v0.5
had no clipboard app (`assets/clip`); and v0.5's Metal bundle lacks the bundle side of the
two-plane 10-bit YCbCr surfaces HEIC photos and HEVC video use. `idroid-installd` and
`idroid-pkgclient` stay this tree's (#1442).

The quick actions sheet is a plain panel of labeled tiles (title, network status with a dot, Home,
Control Center, AssistiveTouch, Wi-Fi, Location, Switch system, Restart iOS with a hold bar), with
no gradients or blur behind it; the floating button is a flat disc. Home sends the Home key, the
way out when Android's gesture takes the swipe up. iOS's Wi-Fi model (#1370) also runs, without
CarPlay, once precise location is granted (`WifiScanPermission.granted`), so iOS shows Android's
Wi-Fi network.

## 0.7-xlipse22

The phone and iPad's Metal bundle is v0.5's again (`PHONE_GPU` in `scripts/build-xlipse.py`): with
v0.7.1's, iOS was laggy on the S24. The rest of 21 stays. A boot menu (`BootMenuActivity`) lists the
installed systems when Xlipse is opened from the launcher and nothing is running, and starts the one
last used after 5 seconds without a touch. 390 points is the default zoom on every panel; a zoom
chosen in Settings stays.

## 0.7-xlipse23

The boot menu shows at every launch with at least one system installed, so Settings can be reached
before anything boots, and has a Settings button; a touch stops the countdown. A restart from
Settings skips it (`BootMenuActivity.CHOSEN`).

Settings → Lock screen at start (iOS systems, off by default) replaces fwprep's `SBDontLockEver`
managed preference with `SBAutoLockTime = -1` before each boot (`GuestFiles.lockScreen`), so
SpringBoard starts on the lock screen and still never locks by itself. iOS asks for a passcode
there although none was set and any code opens it (#1321): ikernel answers AppleKeyStore's lock
state as no passcode (#1180), and what else SpringBoard reads has not been found yet, which is why
the switch starts off.

On boots that are not the first, the splash hands over to iOS as soon as two frames arrive after the
panel link connects (`PanelView.handOffEarly`), instead of waiting for SpringBoard's
`finishedstartup`, so iOS's own start-up shows. The rim that sends a touch as starting on iOS's
bottom edge is 8 mm, up from 5, so iOS's Home gesture can begin above Android's gesture strip.

## 0.7-xlipse24

Lock screen at start is on by default and now works the way `fwprep data -lockscreen` does: the
`SBDontLockEver` managed preference is removed before each boot. In 23 it was replaced by
`SBAutoLockTime = -1`, and SpringBoard still went straight to the Home Screen. With locking
allowed, iOS also locks after its own Auto-Lock time; a touch on the dark panel sends the power key.

A swipe down that starts 8 to 14 mm below iOS's top edge, under Android's status bar strip, reaches
iOS as a swipe from the top edge, for Notification Center and Control Center. The touch is held up
to 150 ms: if it moves down past the touch slop it starts on the edge; if it lifts, stays put or
moves another way, it starts where it is, so buttons near the top of apps still work.

## 0.7-xlipse25

iDroid's main branch up to `cf073b2` (20 commits after v0.7.1): the commpage's CPU quiescent
counter moves, so `dispatch_once` tokens finish and typing no longer stops (#1334); a semaphore's
waiter keeps its signal when the semaphore is destroyed (#1584); `SO_NREAD`, `SO_NWRITE`, NECP
options, `TASK_VM_INFO` and cached `task_info`/VM lookups (#1362); Darwin POSIX AIO (#1232); NECP
clients woken when the route's source address changes (#1319); PosterBoard previews without Metal
(#1626); removable system apps staged into bundle containers (#403); `objc_msgSend` without LSE2
(#1539); the Metal bundle's file modes set by `BundleAssets` (#1438), Xlipse's own fix done
upstream's way; Settings deleting an installed system (#1493); macOS geometry matched to the
launch display (#1415); MobileGestalt's cached scale refreshed (#1388); paced high-refresh Home
Screen drags (#1600, the app's part: it waits only at 90 Hz and above); Japanese.

Left out: `metal2vulkan` 0043 and 0044 and `reims-vgpu` 0024 from #1600. 0044 records colour
passes into secondary command buffers to drop memoryless stores, a Vulkan path the Xclipse has
never run (measured on an Adreno 840); 0043 is pass tracing; 0024 is in the Metal bundle, which
like the iPad's four-channel speaker (#1551) runs inside iOS and needs Xcode and a new iDroid
release. #1568's audio and haptics rewrite overlaps Xlipse's own sound-delayed haptics and Music
Haptics gain (0.5-xclipse5), which stay.

The top pull-down zone (24) applies to the iPhone and iPad only, not the watch's smaller screen.

## 0.7-xlipse26

iDroid's main branch up to `f2adafd` (v0.8, 78 commits after `cf073b2`). Taken whole: the Lock
Screen clock over the Mercury wallpaper (#1605: a surface keeps its bulk attachments, IOSurfaceRoot
method 27 and trap 9, with #776's key-value attachments), Android's Wi-Fi state on en0 (#235),
location (#888), Apple Pencil (#1359), landscape boot and rotation (#1360), hold for Home, Back and
App Switcher in the quick actions (#846), IPA and TIPA installs from the share sheet (#1295, the
app's and installer's part), an app's `fork()` and `posix_spawn()` refused (#1651),
`--system-env` (#624), PACGA in software where cores disagree (#1612), Safari's image loss on TCP
FIN (#1350), `thread_info` (#1271), and the other kernel, fwprep and app fixes of the range.

**Faster GPU paths, a switch.** Upstream's newest render pass changes are in the patch series
(`metal2vulkan` 0045 to 0050, `reims-vgpu` 0025 to 0028) but run only when gpu-host is started
with `XLIPSE_GPU_FAST=1` (`metal2vulkan` 0051, `reims-vgpu` 0029): memoryless stores through
secondary command buffers (#1600's 0044), the render area narrowed to the scissors (#1276), clears
from `UNDEFINED` (#1276), the inline pass begun at the first draw (#1697) and display swapchain
images without `INPUT_ATTACHMENT` (#1708). None has run on an Xclipse. Settings → Faster GPU paths
(off at first) sets it; a boot with it on leaves `ios-gpu-fast-trial` until the Home Screen is up
(`HomeReady`), and a start that finds the file turns the switch off (`Gpu.fastPathsThisBoot`).
Without the variable the runtime behaves as in 25. The Qualcomm-only rebind (#1650) and pass
tracing (#1600's 0043) are in the series as upstream has them; the NEON shadow-chunk compare
(#1600's `reims-vgpu` 0024) runs on the CPU.

**Sileo could not install tweaks.** `idroid-installd` ran apt with its own descriptors, and Sileo
asks apt for progress on fd 5 (`-oAPT::Status-Fd=5`, `-oAPT::Keep-Fds::=6`). The child inherited
the daemon's sockets, so apt's status lines went into the client's framed reply and broke it. apt
now starts with only a status pipe at fd 5 and `/dev/null` at fd 6
(`POSIX_SPAWN_CLOEXEC_DEFAULT`), the daemon relays the status as `S` frames, and
`idroid-pkgclient` writes them to Sileo's fd 5. The daemon's sockets are close-on-exec and a
client that hangs up no longer raises `SIGPIPE`. Sileo's signature asks for no sandbox, so #1651
lets it start `giveMeRoot`.

`idroid-location` is built with Theos in WSL beside the installer and carried in the APK; fwprep
adds its job when the file is there. Not carried: Install.app (the share sheet's iOS half, needs
`actool`), the PanVK and Turnip drivers (`gpu/patches/mesa` is dropped), the beta update channel
(Xlipse has no beta builds), and upstream's camera switch, which Xlipse already has as Settings →
Camera.

Two bridges for Wi-Fi now: upstream's (`--wifi-socket`, `WifiLink`) for every iOS boot, and
#1370's `WlanLink` (`IDROID_WIFI`) only for wireless CarPlay, when `--wifi-socket` is left out.
Xlipse's `wifi_ioctl.h` declares `trap::wifi`, so calls to upstream's are written
`::idroid::wifi::`.

The comment stripper had removed `//go:build` lines and the cgo preamble of
`tools/fwprep/pacga_*.go`, which Go reads; both are back, and the stripper keeps Go directives and
a block before `import "C"`.

## 0.7-xlipse27

Opening an app still lagged on the S24 while steady scrolling was smooth: the first seconds in a
new screen are pipeline compiles, texture-size questions queued behind other work, and completion
deliveries waiting on locks. Upstream had fixes for each (#1374's series, consolidated with #1341
and #1451 as #1676, and #1375's texture-size work). They are in now, measured on the S24
(SM-S921B) one path at a time behind Settings → Faster GPU paths, which stays off by default.

The new paths run only when the Vulkan driver reports a Samsung Xclipse 920 or newer: device
creation checks vendor `0x144d`, Samsung's proprietary driver, and the device IDs the stock
drivers report (920 `0x73a0`, 940 `0x02600200`, 950 `0x03600200`, 960 `0x04600200`), recorded in
the gpu-host log as `xclipse=true`. A `files/gpu-fast-mask` file (one number) selects single bits
for measurement; without it every bit follows the switch. Other GPUs record exactly as in 26.

| Change | Source | Why |
| --- | --- | --- |
| Pipeline cache: the startup cache merges into the seeded one instead of being discarded, and a warm cache flushes after 1 MiB of growth instead of a quarter of 20-60 MiB | #1676 (`metal2vulkan/0053`, bit 1) | Pipelines compiled before seeding finished used to be lost, and new pipelines in a warm cache could wait for a 25% larger flush that a killed host never reached: recompiles at the next app open |
| Render encoder argument tables and push scratch are recycled per command buffer instead of allocated per pass | #1676 (`metal2vulkan/0054`, bit 2) | backboardd makes about ten passes a frame; each allocated its tables anew |
| Render-pass begin/end attachment barriers scoped to their real stages and accesses; the two global `ALL_COMMANDS` memory barriers dropped where the pass opens a fresh command buffer or wrote nothing | #1676 (`metal2vulkan/0055`, bit 4) | A pass cost about 0.8 ms of GPU time beside its draws (0.5-xlipse12), much of it full-GPU stalls at its edges |
| Shared-memory coherence ranges: larger stack capacity, dedupe against the last four ranges, early-out when nothing is in flight | #1676 (`metal2vulkan/0056`, bit 8) | Less heap churn and fewer redundant flushes of Shared ranges per submission |
| Copied-buffer chunks compare against the baseline with `memcmp` before any stack copy | #1375 (`reims-vgpu/0031`, bit 16) | `copy_in_use` and `merge_back` zeroed and copied 4-12 KiB per unchanged chunk; upstream measured sync throughput +29-30% |
| Shader-compile workers run at nice +10 on Android | #1676 (`reims-vgpu/0032`, bit 32) | Background compiles stop contending with the compositor's threads during an app open |
| `HEAP_TEXTURE_SIZE_AND_ALIGN` cache misses answered in gpu-host straight from the device, and the descriptor's uninitialised `reserved_2c` cleared in the cache key | #1375 (`reims-vgpu/0030`, gpu-host, bit 64) | Core Animation asks these constantly during transitions (735 times in one measured gesture run here); misses queued on ring 0 behind pipeline and surface work |
| gpu-host: control-ring replies batched under one lock (64 at a time, flushed on a drawn present and at drain) and notified after unlocking; display-ring signals likewise; the `-v` command-buffer scan runs after the wakeups and off `lock_`; presents and submits post without a heap copy each | #1451 and #1676 (gpu-host, always on) | Completion delivery spiked to 983 ms in one measured app-open second here; upstream's Exynos log showed 92 ms max before this batching |
| Frame hint and GPU placement reuse their scratch vectors instead of allocating per refresh and per scan | #1341 (gpu-host, always on) | Deletes allocations on the frame path during app opens |
| ikernel: a thread's applied QoS tier is cached, so repeated `libdispatch` QoS updates skip the affinity syscall, and cached only after the syscall succeeds; a new pthread starts from its creation QoS (`PTHREAD_START_QOSCLASS`) instead of its creator's mask; a creator that never recorded a baseline passes the process base affinity captured at start; CPU tiers fall back to `cpu_capacity` where cpufreq yields nothing | #1341 and #1676, into `kernel/cpu_topo.h` (always on) | A utility thread's E-core mask leaked into threads it created, pinning foreground work until it asked again; repeated same-tier updates paid a lock, a table scan and two syscalls each |

Measured on the S24 with one fixed gesture script (Home Screen drags, then Photos, Settings,
Camera and Clock opened and scrolled, `adb input` gestures, ~1 minute of log per config; a single
run per config, so treat small differences as noise). `off` is this build with the switch off,
`mask0` the 26 fast paths alone, `mN` one new bit alone, `on` everything:

| Config | fps (mean) | size queries: total ms / count | delivery p99 mean / max | longest frame |
| --- | --- | --- | --- | --- |
| off | 26.2 | 3141 / 735 | 17 ms / 983 ms | 208 ms |
| mask0 | 25.9 | 3623 / 1551 | 11 ms / 230 ms | 268 ms |
| m1 pipeline cache | 31.8 | 2591 / 1380 | 12 ms / 123 ms | 290 ms |
| m2 encoder recycle | 28.8 | 2844 / 1627 | 13 ms / 83 ms | 194 ms |
| m4 barriers | 26.5 | 3344 / 1617 | 9 ms / 48 ms | 172 ms |
| m8 coherence | 30.3 | 2568 / 1582 | 7 ms / 67 ms | 169 ms |
| m16 copied compare | 29.6 | 2141 / 1089 | 7 ms / 57 ms | 308 ms |
| m32 compile nice | 32.1 | 2021 / 1327 | 10 ms / 147 ms | 164 ms |
| m64 size direct | 27.0 | 2907 / 1599 | 25 ms / 249 ms | 383 ms |
| on (all) | 33.1 | 1572 / 1267 | 6 ms / 82 ms | 144 ms |

Every fast boot reached the Home Screen (no trial was undone), Home Screen, Photos and Settings
rendered cleanly in screenshots, and the only refused pipelines were the widget's pre-existing
`primitive_gradient_fragment` (0-3 a boot, with the switch off too). All-on is the fastest and
smoothest measured form, and the delivery-latency spikes of app opens are largely gone. On that
evidence the owner approved turning Faster GPU paths on by default for Xclipse phones in the
next release; 27 itself keeps it off by default, and the automatic fallback (a boot that
never reaches the Home Screen turns it off) is unchanged. Because `off` here is the new build
with the switch off, the gpu-host and ikernel rows above are in both `off` and `on`; their gains
over shipped 26 were not isolated by re-measuring 26.

Not taken, with the device log (`feedback_loop=true` on the S24) as the reason: #1676's lazy
`no_inputs` pipeline, lazy resumed render pass and framebuffer cache, and its Adreno-only
pass-restart skip (all three run only on devices without the attachment feedback loop, which the
Xclipse has); #1375's single-pass fetch triangles and unordered two-plane blends (own-inputs
paths, likewise unreachable here; Xclipse already blends XR10 through 0042-0044); #1375's StandBy
poster prune (adds a static SQLite to fwprep, about 1.8 MB, for a crash loop not seen in these
S24 logs); and #1341's topology header as a replacement (it repeats `kernel/cpu_topo.h`; its
increments above are taken into that file instead). Fast pipeline linking, Turnip, PanVK and Mesa
stay out, as before.

The first boot after updating flushes the pipeline cache once where the 1 MiB growth bound
applies, and the S24's first visit to each screen can still stutter while its pipelines compile;
the compiled pipelines are kept for every boot after.

## 0.7-xlipse28

Two changes on top of 27, both checked on the S24 with screenshots.

**Buttons at the very top are tappable again.** In jiggle mode the Cancel/Add pills sit at about
42 px from the top (2 mm), inside the 8 mm rim band that used to remap every touch there to
`y=0`, so taps landed on the status bar and the buttons could not be hit. The top rim and the
pull zone are now one hold zone: a touch starting within the top 14 mm is held up to 70 ms
(was 150 ms) and delivered where it started, so taps and other moves land on the button; a
downward move past the touch slop instead sends the touch from the top edge, with interpolated
moves from the edge to the finger so iOS's Control Center and Notification Center pans engage.
Verified on the S24: both jiggle pills respond to taps, a pull-zone swipe from the right opens
Control Center, from the left Notification Center, and a rim swipe opened Control Center too
under injected input. With a real finger, a swipe starting in the status bar itself can still
be taken by Android's status bar (the top system-gesture inset is 0 on the S24, and a top
gesture-exclusion rect changes nothing there); starting just below it, in the pull zone, is
reliable, as before.

**Faster GPU paths are on by default**, as approved after 27's measurements. Absence of files
now means on: an explicit off is stored as `ios-gpu-fast-off`, and the trial fallback (a boot
that never reaches the Home Screen) writes that marker, so a failed boot still turns them off
for good. Verified on the S24 with no setting files present: the boot logs `xclipse=true` with
the paths active. Settings → Faster GPU paths still toggles them.

## 0.7-xlipse29

Built without a phone attached this time, so every GPU-path change here is either host-CPU
bookkeeping with identical results or gated off until it can be measured on an Xclipse.

**Sileo tweaks install again.** Tweak packages depend on `mobilesubstrate`, which nothing
provided: the staged bootstrap had no ElleKit and no injector, and injection additionally
required an opt-in marker nothing ever created. `build-sileo.sh` now stages the pinned ElleKit
1.2 rootless deb (sha256 checked against its repository index) into the bootstrap like Sileo,
registers it in dpkg status with its `Provides: mobilesubstrate (= 99)`, and adds the ElleKit
repository to the apt sources. Its layout matches the injector paths ikernel already checks,
and injection now also opts in automatically when an injector dylib is present. Safe-mode
protections are unchanged. The first boot after updating stages the new bootstrap; tweak
installs from Chariz/Havoc then resolve their dependency, and tweaks load in SpringBoard and
apps. Not measured on a phone this round: if a tweak still refuses, share the logs.

**Icons stop being remade after a minute away.** An unreferenced surface shape survived only
10 s and only 4 entries per surface, so returning Home re-made every icon's Vulkan image and
refilled it with a GPU copy. With the fast paths on (bit 128), an entry keeps 16 unreferenced
shapes for 120 s; the global cache budget still trims least-recently-used shapes first, and
the existing counters in `gpu-host.log` (`rt-shapes-dropped`, made-again-after-age) show the
effect. Two leaks that fed the same churn are fixed: an ikernel surface whose GPU host still
held its pixels leaked its slot and RAM hole for the boot (now retried at the next surface
creation, at most three attempts), and gpu-host's refused-pipeline cache cleared all 512
entries at once (now evicts the oldest).

**A wedged compile can no longer freeze the screen for ten minutes** (`metal2vulkan` 0060 is
the writable-masks API; `reims-vgpu` 0033-0035): Android compile helpers are capped at 30 s —
Samsung's driver lists no `VK_KHR_maintenance8`, so kernels sampling at a computed offset take
the switch form there, the form whose compiles never finished and took every compile thread
on Turnip (#706). And copied buffers bound only to read-only shader slots no longer pay a
`merge_back` scan of the whole buffer on every completion: the render pipeline's writable
slot masks decide what merges back. That skip is bit 256 and is **off** in the default mask
(bits 0-7) until it can be measured on an Xclipse; set `files/gpu-fast-mask` to 511 or 256 to
try it. The chunk comparison stays the gated `memcmp` from 27 (0031); the thread-boost parts
of the same upstream PR were not taken.

**Upstream fixes cherry-picked** (main since `f2adafd`, comments stripped): IPA members with a
leading `./` kept in the payload and AppleDouble files excluded from the space check (#1735,
#1960), IPA shares carried only in ClipData accepted (#1738), a firmware retry replacing a
corrupt deflated member and resume records bounded by the actual part length (#1740, #1972), a
40 s retry budget for QuartzCore's first display query at boot (fwprep cache patch, phone
stamp `phone-2`) (#1964), semaphore wait-signal validating both rights before the handoff
(#1965, with new ABI records), the first speaker record kept when a listener connects (#1967),
power packets from replaced display links ignored (#1969), held panel keys released when the
input socket closes (#1971), palm rejection propagated per pointer (#1975), clonefile copies
preserving timestamps (#1976), and `F_GETPATH` keeping the original name of unlinked temporary
files (#1977, with ABI records). Looked at and not taken: the Vulkan 1.3 adapter for
Vulkan 1.1/1.2 Mali drivers (#1550, not Xclipse), the epoll peer watcher (#1829, idle-path
only and conflicts with 27's batching), the Exynos perf-level probe (#1879, repeats
`cpu_topo.h` as #1341 did), the XR10 feedback-loop blend PRs (#1856, #1963, #1760, already
covered on Xclipse by 0042-0044), shadow persistence (#1803, `!feedback_loop` only), and
compile-worker reduction with default-off timing logs (#1852).

**The IPA install popup matches the app now.** It dropped its one-off glass sheet and blur for
the flat card dialog background every other dialog uses, gained a bold title ("Installing in
iOS" for tap-to-install, history from Settings), a real button under a rule instead of a bare
text label, the progress bar's track tint with the bar gone when idle, app separators and row
sizes, stage-coloured failure detail, and a height-capped list so the button stays reachable.
Opening it twice no longer stacks dialogs, and the first render waits for the queued job
instead of flashing the empty-history line.

**No comments left in Xlipse-owned code.** The last fourteen real comments (one assembly
trailing comment, three entitlement XML comments, one Python heredoc comment, six Python
docstrings, and the comment lines inside `tools/fwprep/go-apfs.patch`, whose hunk counts were
recomputed and re-verified at fuzz 0) are gone; SPDX lines, shebangs, Go directives and cgo
preambles stay. Upstream comment lines inside `gpu/patches/` context remain, because patches
must apply to upstream sources; lines we author there are comment-free. AGENTS.md records the
rule for the whole tree.

## 0.7-xlipse30

Merged upstream iDroid main to `18505b66` (about ninety commits past the cherry-picks in
29), resolved file by file with Xlipse's additions kept. Built and compile-verified here
(ikernel, gpu-host at `-Werror`, fwprep, the Java app, the signed APK) but **not yet run on
a phone**: the panel/audio sockets, the host's peer watcher and the orientation lock are
new code paths on the Xclipse, so the first boot on the S24 is their test. If iOS does not
draw, share the logs (Settings → Share logs); `files/gpu-host.log` should still show
`client N opened` lines when iOS opens the GPU, and `files/ikernel.log` names the panel
link it listened on.

**Panel and speaker move to private Unix sockets** (#144). Upstream now serves the panel
and audio links on sockets in the app's own directory instead of TCP ports any program on
the phone could hold or join. Xlipse keeps its dynamic TCP port beside them (allocated at
boot, recorded in `files/panel.port` when it is not the default, `--panel-port` in
`files/ikernel.args` still overrides), so `tools/panel.py` and the Bluetooth dev scripts
keep working; the app itself uses the sockets (`panelAnswers` checks the socket, with the
TCP check kept for a still-running previous boot).

**The GPU host's peer watcher and per-caller wakeups** (#1829, #1806, #1929). Connection
peers are watched so a vanished guest wakes only its own waiters; control replies still
batch (held until 64 replies or the end of the drain, then flushed together) and then wake
only the waiting caller. Our inline CPU-placement code is gone in favour of upstream's
`gpu/host/gpu_perf.hpp`, which reads the same cpufreq policies but intersects the
performance-core mask with the CPUs this process may run on and with the online CPUs, and
logs the plan it actually applied. The scaler surface lock now takes the peer watch too.
The cameracaptured deprioritisation from 27 stays.

**Kernel and app, upstream**: the epoll-backed kevent deadline clock (#2053) with closed
kqueues reclaimed separately from workloops, Mach reclaim buffers, closed-kqueue and
`kobj` counting fixes, the codesign parser extracted to `codesign_parse.h` (its `sha256`
is the one codesign now calls), rename hardening (no-links flag, sealed macOS paths,
app-bundle rename denial), the audit `call == 182` answer, background-QoS niceness (#921)
running beside `cpu_topo`'s tiers (the `--no-qos-nice` switch turns the niceness off),
thread spawn that waits for the guest thread to register and reports creation failure
(our create-tier and baseline capture ride along), jetsam's `mem_level` restored (the
merge had dropped the field while keeping the shedding code), a duplicated
`panel_key`/`g_key_sources` removed, cursor image and position from the Mac pointer
(hidden when the panel powers off), orientation-lock sync between the app, ikernel's
`/dev/idroid-orientation-lock` and the installer's helper, the microphone bridge and its
Settings switch, the camera switch, shutdown-all from Settings, wallpaper posters
refreshed when the GPU host starts (`PosterCache`), and `files/ikernel.args` handling in
`scripts/run.sh` (`IDROID_PREPARE=skip|only`).

**fwprep**: launchd prune stamp `p1-2-v19` with the account services (`cloudd`, `apsd`,
and friends) split into their own list that stays disabled on the watch and is re-enabled
on the phone next to our rapportd/accessoryd/caraccessoryd/carkitd; phone cache patches
stamp `phone-4` including the new `.09` pad-CPU patch and the `.11` patch moved to the
`phone` flag; Mac cache stamp `mac-3`. The first boot after updating re-applies the cache
and launchd prunes once.

**Not taken, as before**: Turnip, PanVK and the Mesa driver build, the Vulkan shim and
the 1.1/1.2-to-1.3 adapter (the Xclipse driver is already 1.3, and the adapt files were
deleted rather than carried dead), the Turnip-mode Settings chooser, and upstream's
renumbered `metal2vulkan` series with its new pin `88dec0fc` (#2029). The GPU libraries
stay on our proven series against `ea3ae5c` (`sources.lock` and `gpu/patches/` are
byte-identical to 29); rebasing the Xlipse patches (0042-0044, 0051-0060, reims 0024,
0029-0035) onto the new pin is Phase 2, started only on the owner's word and only with
the phone attached to measure it, since the new series' paths have never run on an
Xclipse. The build now compiles the app against the android-37 jar (upstream's
targetSdk 37), preferring `android-37.0` when present.

## 0.7-xlipse31

Merged upstream iDroid main to `aece28c` (v0.9, seventy-four commits past `18505b66`),
again Phase 1: `gpu/patches/` and `gpu/sources.lock` are byte-identical to 30 after the
merge auto-took upstream's unnumbered series (#2130) and the mesa patch; the v0.9 APK was
downloaded and inspected (its bundles are still wire 3, phone bundle 20 KB larger than
v0.7.1's) but not carried — its Vulkan paths have never run on an Xclipse, and the phone
was not attached to measure them. Compile-verified here (ikernel, gpu-host at `-Werror`,
fwprep, Java app, signed APK), not yet run on a phone.

**Settings toggles are switches now.** The five Xlipse tap-to-toggle rows — iOS camera,
Liquid Glass, reduced motion, the Xclipse GPU paths and Faster GPU paths — used plain
rows with an On/Off line; they are `ui.switchRow` switches like the rest of Settings,
keeping their On/Off detail text and the same setters.

**From v0.9 that fits the Xclipse:** the AVC/HEVC decoder experiment (off by default,
our AVC encoder path untouched), the performance overlay, the serial-number setting,
tall-screen and pixel-perfect display modes, safe mode, slow-boot help, Files both ways
and the read-only Android folder, Maps widget snapshots, the shared `fsgetpath` inode
cache in shared memory (2048 striped entries), the proc_info/coalition expansion, the
network rework (#650), fwprep `.dmg` reading and prune updates, dialog unification, and
the tall-screen/rotation changes (iOS now follows Android's auto-rotate; with it off iOS
starts portrait-locked, as upstream warns).

**IPA fixes worth noting for sideloaded apps** (see the Discord note below): symlinks in
IPAs are preserved when unpacking (#2155) instead of becoming text files that broke
frameworks, and executables whose signature lacks keychain entitlements are re-signed
with them (#2147).

**Cherry-picked from still-open upstream PRs**, each adapted and rebuilt here:
#2188 (a semaphore waiter keeps its signal when its port slot is reused — the
mach-semaphore-failure class), #2204 (re-sign XML-only-entitlement signatures so DER
entitlements exist on device), #2196 (texture-size cache keys also normalize swizzle,
completing our reserved-field normalization from 27), #2140's tip commit (the frame-hint
reporter thread sleeps until a handover instead of waking ten times a second, and the
`-v` present diagnostics sort/log on a background thread off the present path — our
scaler 5-argument `report()` and batching survive as a delegating overload; the rest of
that PR's stack, the bounded completion service and deferred pipeline answers, reworks
the ring drain our reply batching depends on and is deferred until it can be measured),
and #2197 (the requested refresh rate is re-asserted when the panel regains window
focus). Still-open PRs looked at and left for Phase 2 or later: the patch-series ones
(#2198 BGRA10_XR blends, #1963/#1760 XR10 feedback-loop blends, #1834 decode branch,
#1480 raster-order preference — a no-op on the Xclipse 940, which has neither raster
order nor coherent tile-image reads, per PR #943's probe), the small kernel-correctness
ones (#2207 shebang exec, #2208 dataless rm, #2210 cloexec pipes), and the large feature
ones (#2191 backups/instances, #2113 opt-in Sileo, neither needed this round).

**Discord (and similar sideloaded apps) crashing at launch.** Two causes that applied to
0.7-xlipse30 are fixed here: symlinks inside the IPA were unpacked as text files,
breaking frameworks (#2155), and an already-signed executable with XML-only
entitlements kept a signature with no DER entitlements, so on device it had no
entitlements at all (#2204, on top of #2147). Reinstall the IPA fresh on 31 before
judging it. What remains open upstream is App Groups: the installer creates group
containers only for its own folder extension, not for a sideloaded app's declared
groups (upstream issue #36, still open; Discord declares one for its share/widget
extensions), which can end such an app at launch. Also confirm the IPA is a decrypted
build — an untouched App Store IPA is FairPlay-encrypted and cannot run. If Discord
still crashes on 31, share the logs right after the crash (Settings → Share logs,
before reopening it) or the crash report from iOS Settings → Privacy & Security →
Analytics: the exception and backtrace separate a dyld/framework load failure from a
missing-container abort, and that decides the fix.

## 0.7-xlipse32

Merged upstream main to `c47c1ea8` (the quick-actions grid landed and was reverted
upstream within those three commits, plus a CI change — net code change is the
cherry-picks below), and cherry-picked the still-open PRs that help on an Xclipse.
`gpu/patches/` and `gpu/sources.lock` are byte-identical to 31 again: the Phase 2
rebase was started this round — the December 15 pins (`metal2vulkan` `13d88d6e`,
reims `35ae0d81` from upstream's rebase PR) were fetched and upstream's new series
applied cleanly onto the metal pin — but our first Xlipse patch (0042, XR10
feedback-loop blends) then conflicted semantically with upstream's #1812 blend
rework in five files. Resolving shader-lowering conflicts blind, with no phone
attached to check a single frame, risks wrong colors or a black screen, so the work
trees were restored to the proven applied refs. Phase 2 stays pending a
phone-attached session; nothing Vulkan-side changed in 32. Compile-verified here
(ikernel, gpu-host at `-Werror`, fwprep, Java app, signed APK), not yet run on a
phone. Everything GPU-adjacent here ships only in Xlipse's Xclipse build and changes
host bookkeeping, not device feature paths.

**Cherry-picked from open PRs, adapted and rebuilt here:** #2256 (gpu-host skips
surface-retire wake broadcasts when no surface waiter is listening — fewer unrelated
wakeups on the retire path); #2245 (the mach_vm deferred-reclamation ring ABI fixed
for exactly our firmware, 27.2.1 — wrong offsets meant guest reclamation accounting
read the wrong ring slots); #2235 (`THREAD_IDENTIFIER_INFO` now populates
`dispatch_qaddr` from the pthread registration, `vm_read_overwrite` implemented,
and the missing `task_info` flavors answered as XNU does); #2248 (fwprep consolidates
four per-client macOS XPC services into shared `User` instances and drops five
x86-64-only bundles from the launchd tree state — measured upstream on an Exynos
tablet at 293 → ~170 guest processes and swap 5.5 → ~3 GiB, which is the macOS
profile on our phones too); #2224 (DNS: `dnsproxyd` CNAME drains no longer abort
resolution, unreachable global IPv6 fast-fails instead of stalling 26–75 s on
IPv4-only networks, and VPN/464XLAT DNS is forwarded so configd elects en0 — our
CarPlay `accessory_route` in `connect_socket` is preserved alongside).

**Looked at and not taken:** #2227 (stalled-present reporting and service-loop lock
changes fight the reply batching measured in 27 for an unmeasured micro-win),
#2258 (ARM Mali only), the patch-series PRs (#2247 ordered BGRA10_XR blends, #1253
fetching-draw instance splitting, #1835 vertex work beside fragments, #1833
colour-read store, #2198/#1963/#1760 XR10 feedback blends, #1834 decode branch) and
the rest of #2140's stack — all Phase 2, on the new pins, with the phone attached.
#2259 is 27.3/macOS-profile compatibility for a firmware we do not ship; #2257 and
#2251 are macOS UI toggles, not performance.

## 0.7-xlipse33

Bug-fix round from on-device reports; the GPU drivers are unchanged from 32 (the proven
`ea3ae5c` series plus the measured fast paths — the December rebase stays out until its
corruption is bisected, see 32's Phase 2 note in AGENTS.md). Built and verified here
(signed APK, asset inventory checked), not yet run on a phone.

**iDroid Assistant is bundled again.** Tapping it used to toast "not bundled with the
app": since 31 the app code looked for `assets/share/` (v0.9's Install.app and share
extension), but the build still took guest parts only from v0.7.1's APK, which has no
share assets at all. `build-xlipse.py` now also takes `assets/share/` plus v0.9's
`idroid-sensors.dylib` and `idroid-map-snapshot.dylib` from the v0.9 APK (the kernel
has inserted those two whenever present since 31, but no shipped APK ever contained
them). The v0.9 APK is sha256-pinned in the script like the v0.5/v0.7.1 ones.

**Sileo tweaks install again (`mobilesubstrate` missing).** A bootstrap staged by an
older build kept its old `Library/dpkg/status` forever: re-staging skipped the tar's
status file and the stamp-match fast path never looked at it, so packages added to the
bootstrap since (ElleKit, whose `Provides: mobilesubstrate (= 99)` is what tweak
packages depend on) never registered on existing installs. Staging now merges any
bootstrap packages missing from the on-device status (keeping user-installed packages
and their state), and the stamp-match path merges too, so the fix lands on the next
boot without a re-stage.

**The guest installer daemon builds again and is current.** `idroid-installd.m` had
sourcel-level merge damage from 31 (an unclosed block in `installEntry` and a
`signBinary` call missing its `allowResign` argument in `registerJBApps`), so the
binary in 29–32 APKs predated the v0.9 merge (no App Group registration, no
orientation-lock sync). Rebuilt here with Theos in WSL; it now carries both.

**Motion switch fixed.** Settings → Motion passed the *reduced-motion* flag as the
switch state, so full motion (the default) showed the switch off. The switch now
shows on when full motion is set and stores the inverse in `ios-reduce-motion`.

**Boot splash note.** After the boot animation, the splash now also says iOS may lag
a little when it first appears and turns smooth about 5–15 seconds after the Home
Screen, so the normal warm-up is not mistaken for a hang.

## 0.7-xlipse34

The boot splash note from 33 reworded and enlarged at the owner's request: the em
dash is gone in every locale (the English now reads as two plain sentences ending
"about 5 to 15 seconds after the Home Screen"), and the note is drawn at 0.032 of
the short edge instead of 0.028. Version 0.7-xlipse34 (460). This is the combined
public release for the 33 fix round plus this polish; everything else is 33, GPU
drivers unchanged. RELEASE.md carries the full user facing draft for this release.

## 0.7-xlipse35

Two on-device jailbreak bugs. First, Sileo installs died in dpkg with
"error creating new backup file var/jb/Library/dpkg/status-old: Permission
denied": dpkg could not create its status backup because the bootstrap's
dpkg and apt state directories and status file carried guest modes the
unpacking process may not write under ikernel's synthesized ownership
(Android-side chmod sets host modes only, and guest uid mapping does not
make the app's files root-owned in the guest). `ensureSileoRuntimeDirs`
now marks the apt and dpkg trees (and the tweak landing dirs,
MobileSubstrate DynamicLibraries and PreferenceBundles) 0777, the status
file and any stale status-old 0666, and the status merge chmods 0666 too.
Second, respringing froze the app (and could wedge the phone): every
respring path SIGKILLed SpringBoard outright, so it died as "host signal 9"
with no teardown, leaving launchd, backboardd and the GPU host to recover
from a corpse. All respring paths now ask politely first: pkgd sends
SIGTERM, waits up to two seconds for the processes to exit, then SIGKILLs
survivors; the sbreload and ldrestart shell helpers do the same
(killall/pkill TERM, ps fallback TERM, sleep 2, then KILL). SpringBoard
exiting through its own handler gives mach port teardown and the
finishedstartup cycle a clean path. Version 0.7-xlipse35 (470). Built and
compile-verified here, not yet run on a phone; if a respring still freezes,
the logs to share are ikernel.log (what SpringBoard's exit looked like,
whether launchd respawned it) and gpu-host.log from that moment.

On the renewed request for App Store and Apple ID sign-in support, the
answer stays no, and it is a hardware fact rather than missing work:
App Store downloads are FairPlay-encrypted with keys Apple's servers hand
only to devices whose Secure Enclave proves genuine Apple hardware with
factory-provisioned keys, and Apple ID sign-in (Anisette provisioning) is
bound to the same hardware root of trust. A software-emulated SEP inside
ikernel cannot forge signatures from keys that exist only inside real
enclaves, so no amount of ikernel work passes attestation, and this
project does not circumvent Apple's encryption or activation (see
CONTRIBUTING.md). The supported path remains sideloading unencrypted IPAs,
which installs apps that then sign in to their own accounts.

## 0.7-xlipse36

Correction to 35's dpkg diagnosis: the permissions were never the blocker
(the tar dirs are already 0777, and the error survived the 35 chmods).
dpkg's atomic status rewrite creates its backup with a hard link
(lib/dpkg/atomic-file.c, "error creating new backup file"), and Android
refuses link() for app processes with EACCES. dpkg falls back to copying
only on EXDEV/EPERM, so EACCES was fatal. ikernel's B_link/B_linkat handler
now falls back to a copy for regular files when the host link refuses
(EACCES, EPERM, EXDEV, ENOSYS, EOPNOTSUPP), reusing clone_tree with mode,
owner and flags preserved; the existing WebKit blob fallback still runs
first, and directories still fail as they should. Version 0.7-xlipse36
(480). The 35 chmods stay (harmless, and the status merge needs a writable
status for its own appends on some uid mappings). Built here, not yet run
on a phone: if Sileo still fails at the same line, the next suspects are
the rename and fsync steps after the backup, and ikernel.log's path log
will show which call returns what.

## 0.7-xlipse37

The 36 link fix worked: Sileo installs now unpack and set up (Cylinder and
preferenceloader completed), and the failure moved to the next step.
"Error: Unable to register /var/jb/Applications/Sileo.app" came from the
real uikittools uicache binary, which dpkg runs directly during trigger
processing (bypassing pkgd's uicache handler, which only sees giveMeRoot
calls) and which cannot register apps through MobileContainerManager in
the guest. Registration is our installd's job (registerJBApps on every
inbox scan and at finishedstartup), so `ensureSileoRuntimeDirs` now
overwrites /var/jb/usr/bin/uicache every boot with the .wake stub:
writing to the inbox FIFO wakes installd, whose scan registers the JB
apps, and the stub exits 0 so dpkg triggers succeed. build-sileo.sh's stub
was conditional on the path being absent, so the bootstrap's real binary
always won; it now writes unconditionally for future tar builds. Also:
the virtual stub packages (firmware, cy+os.ios, cy+cpu.arm64,
org.swift.libswift, libkrw0-plugin) now get empty .list files, silencing
dpkg's "files list file missing" warnings on every install (they also
flood Sileo's log view, which renders the whole log at once; with the
warnings gone the remaining log is short). Version 0.7-xlipse37 (490).

## 0.7-xlipse38

Scanned upstream (64 new main commits, 96 open PRs) and merged main to
`c8171364`, then cherry-picked the small self-contained open PRs that help
any GPU and therefore an Xclipse build: #2486 (kernel scaler skips
blending clears/opaque pixels over video), #2487 (Installer coalesces
short ZIP reads), #2469 (BundleAssets stamp-miss buffer reuse), #2461
(PosterCache batched texture scan), #2412 (trailing-slash paths require
dirs, with pathtrailtest), #2449 (mach_port_destroy, MIG 3205),
#2463 (mach_port_peek), #2473 (task_threads for the calling task; its
signals.h declaration restored by hand), #2306 (gpu-host places client
threads when they start and forgets placements when they end). #2311
(rvg-helper frame-critical) was already in via the merge. GPU drivers
unchanged: the proven `ea3ae5c` series, pin rebase #2242 stays Phase 2
(it corrupts on the Xclipse 940). Looked at and not taken this round:
#2485 (metal2vulkan patch series, Phase 2), #2476 (GPU worker scan and
touch overhead; touches our simplified Gpu.java, PanelView and Settings
and needs device measurement), #2446 (IOSurface ref cleanup and GPU
client reset, +3369 lines across ipc/proc/gpu) and #2447 (IOSurface I/O
off the surface lock, +1227): both kernel reworks want a phone-attached
test before they land blind. Adreno/Mali/PanVK/Turnip work skipped as
always. The merge itself, with Xlipse's divergences preserved, is in the
merge commit message. Version 0.7-xlipse38 (500). Built here (ikernel,
gpu-host at -Werror, fwprep, Java, guest daemons rebuilt in WSL, signed
APK), not yet run on a phone.

## 0.7-xlipse39

Second `/startscanning` pass. Merged upstream main to `b8ea4818` (19
commits): the Wi-Fi nearby-scan bridge (#2504), #2447's IOSurface
attachment I/O off the surface lock (landed upstream; grafted beside
our dying-surface retry), #2227's stalled-present FrameHint reporting
(landed upstream; the drawn flag threaded through our
report/report_later API, with timed-out presents now reported from
gpu-host present()), #2493/#2494/#2465/#2522/#2349/#2560 fixes, the
CA variable-blur envs (#2559, in Gpu.java and boot-gpu.sh), and
#2449/#2486/#2469/#2487 landing upstream (the duplicate
port_destroy from our 38 cherry-pick dropped). Cherry-picked from
still-open PRs: #2429, #2462, #2577, #2569, #2562, #2643, #2583,
#2587, #2561, #2564, #2586, #2567, #2566, #2582, #2585, #2571,
#2615, #2632, #2592, #2426, #2265, #2255, #2574, #2551, #2541,
#2610, #2337, #2327, #2103, #2085. Several declarations dropped by
conflict resolutions were restored by hand (signals.h
set_dispatchqueue_offset/try_heal/copy_live_thread_ports,
iosurface biplanar_format, BootStats single requestsGpu with the
bluetooth width-1 flags folded into optionWidth).
build-xlipse.py's fwprep step now prepares a patched go-apfs copy
(owner patch, as with-apfs.sh does) because image.go uses UID/GID.
GPU drivers unchanged from 38 (proven series; #2242 Phase 2 still
blocked on the Xclipse corruption bisect). Still not taken: #2446
(+3369 IOSurface/ipc rework, wants a phone-attached test), #2476
(GPU worker scan/input overhead, wants device measurement),
#2584 and #2485 (gpu/patches series, Phase 2). Version
0.7-xlipse39 (510). Built here, not yet run on a phone.

## 0.7-xlipse40

Third `/startscanning` pass, run with the phone disconnected, so
build-verified here and not yet run on a phone. Upstream main fetched
to `e8f8d3c0` (168 commits since `b8ea4818`, `v0.10` tagged) and all
115 open PRs scanned. No full merge this pass: a 168-commit merge
cannot be device-verified without the phone, and upstream's GPU work
since `b8ea4818` sits on the December series that misrenders on
Xclipse (Phase 2). Curated takes instead, each adapted to this tree
with comments stripped:

- kernel: #2792's timer-list rebuild tracking in `mk_timer_arm`
  (`track_timer` shared with `insert_in`; registration for timers this
  task owns, scan skipped while a rebuild is pending).
- kernel: #2580 keeps short Mach bodies (up to 24 bytes) inside the
  shared `Msg` block, so small replies, notifications and timer
  expiries take no second arena allocation under the IPC lock.
- kernel: #2668 caps the idle plain GPU socket pool at one per
  process; each idle clientless socket holds a gpu-host client thread.
- perf: #2667 raises the audio and touch link threads (app
  urgent-audio/display priority; ikernel nice -8 under kernel comm
  names), over Xlipse's existing AudioLink sync.
- kernel: PR #2955 checks the root-directory boundary in
  `fd_guest_path` (`path::strip_root`); a path that merely shares the
  root as a string prefix is no longer stripped as if inside it.
- gpu-host: PR #2966 clamps the `snprintf` offset in the signal
  backtrace, whose would-be length could run past the stack buffer.
- gpu: metal patch 0061 backports open PR #2307 to the proven
  `ea3ae5c` series: on the split-fetch path (no raster order and no
  feedback loop, the Xclipse shape) the empty rendering instance is
  no longer ended and restarted before the first split triangle when
  nothing has drawn yet, while `in_place_ordered` still emits the
  by-region barrier. Gated as the new fast bit
  `XLIPSE_FAST_FETCH_SKIP` (1<<9), outside the default mask until
  measured on the S24; the December-only `fetch_split_tail` half of
  #2307 does not exist in this series.

Left for a phone-attached pass: the full main merge to `e8f8d3c0`
(including #2860/#2888 boot work and #2611 hidden-display pacing),
PR #2900/#2688 (IOKit GPU-reply allocations; `iokittest` wants the
device), #2617/#2618 (frame beat and hint wire changes), #2496 (glass
scissor patches, December series), #2960 (shm orphan reclaim inside
the shared arena), #2963 (P-core hotplug placement), #2760/#2789
(`task_threads` key-fallback rework; this tree already answers
`task_threads` from the 32 take), and the Phase 2 December bisect.
Not taken: PR #2294 (software FairPlay emulation: a protection
bypass that still cannot pass Apple's server-side device
attestation, so system Apple ID sign-in and App Store downloads stay
unsupported, as recorded in KNOWN-ISSUES). GPU pins unchanged (proven
series). Version 0.7-xlipse40 (520).

Measured on the S24 the same day with `files/gpu-fast-mask` set to
1023 (bit 9 on): the Home Screen, the populated Weather widget,
opening and closing Weather, and Settings scrolling all render clean
across repeated captures, with no corruption tiles (the December
build corrupted this same widget). The shipped default mask still
covers bits 0-7 only until a scroll fps A/B confirms the gain; the
test phone keeps the mask file meanwhile.

## 0.7-xlipse42

The app now calls itself Xlipse everywhere it speaks to you: the
welcome screen said iDroid even though the launcher label was already
Xlipse, and so did the Settings heading, dialogs, notifications, the
exit report, a firmware error and 53 string files across all
translations. This is 0.7-xlipse40 with only that rename: the kernel,
the GPU series and the behavior are 40's. Functional identifiers keep
their names (`dev.idroid.panel` package, `IDROID_*` environment
variables, `libidroidrelay`/`idroidpanel` libraries, guest paths like
`iDroidInbox` and `iDroidAudio.driver`, log tags). The 41 experiment
was rolled back; its source is kept on the `xlipse41-backup` branch.
Version 0.7-xlipse42 (540).

## 0.7-xlipse43

Measured on the S24 (SM-S921B) against 42 before keeping. iOS's
own frame threads are now under the host's performance hint: ikernel
names the compositor's swap thread once (SwapEnd) and each app's main
thread at its first QoS setup (new `kFrameThread` gpulink request;
spawn type from `psa_apptype` also starts apps at user-interactive
QoS, as XNU does), and gpu-host holds a second ADPF session over
them. On the S24 the guest session engaged (4 to 9+ threads as apps
opened), app open/close worst frame dropped 271 ms to 120 ms and
slow-drag median 49 to 55 fps. Also re-taken from the 41 backup,
measured clean (Home Screen, Weather open/close, Settings scroll,
typing): metal 0062 (fetch-split tail skip), 0063
(`XLIPSE_FAST_SCISSOR`, clip the final scratch discard to the scissor
hint instead of full-frame work in glass passes) and 0064 (default
fast mask covers both bits). Plus the earlier scanning-pass takes
that 42 excluded (AirPlay HomePod clock, en0 IPv6 listing, DNS
publication guard, CoreSpeech on demand, poll/select allocations,
`mach_wait_until` deadline fix, NULL-path EFAULT, refresh-interval
dictionary, loader header/record reuse, procargs exact bytes,
statfs root accounting, TCP speaker listener recovery, panel
fallback bitmap ownership, gpu-host Submit-detach check, GPU cache
marker ordering). Not taken: #2617/#3356 frame pacing (its graft
needs intermediate iokit/input rework our tree lacks), #3139 shader
pre-compilation and #3005/#3006 (need device-verified grafts onto
the proven pins). Version 0.7-xlipse43 (550).

## 0.11-xlipse44

Upstream v0.11.0 merged: the 22 commits after `acd4dec5` (to
`4dd8a9ad`), none Qualcomm-only, so all are in (SpringBoard managed
preferences, rotation refit, camera LED, ultrawide zoom, CPU refresh,
Liquid Glass clock, mic echo cancellation, auto-PiP, GPU texture and
depth-stencil fixes, QoS nice mapping, Mach watch identity,
`m_port_peek`, Night Shift/True Tone, camera presets, SIGILL and
IOSurface diagnostics, shared anon remap export). Resolved
Xclipse-first: no comments in our trees, display text renamed to
Xlipse, driver choices limited to the system Vulkan driver, our
`cpu_topo` kept with upstream's cluster helpers ported in, and the
proven GPU series kept (December pin rebase stays a phone-measured
step).

The app gets back what earlier merges had dropped: the boot menu, the
simple dialogs over the Idroid card style, the update center at
`MavrikSB/Xlipse`, the top-pull and bottom-rim hold touch zones, and
the Xclipse/Faster GPU paths switches (opt-in, off by default, with
the boot trial and backboardd-refusal fallbacks), now also offered in
setup. The splash hands off at iOS's first drawn frame and the boot
chime plays 2 s later. Sileo is on by default, and turning it off
removes `/var/jb` at the next boot. The privilege row says what is
missing (Shizuku not running, permission not granted, no root) and
Root is tried as soon as it is chosen. Version 0.11-xlipse44 (560):
the base is now iDroid v0.11.0.

## 0.12-xlipse45

iDroid main merged to `648bf35b` (v0.12.0 and after it), with the December 21 GPU series.
**Not yet run on a phone.**

The December GPU series drew noise over glass and moving content on the S24. The earlier bisect
tried iDroid's patches one at a time and not the 300 commits of `metal2vulkan` that came with the
pin itself. Three of the driver's paths in it were new to the Xclipse, and none was measured there:

| Change | Why |
|---|---|
| Pipelines are made whole, never linked from libraries | The pin links every pipeline from `VK_EXT_graphics_pipeline_library` parts. That froze the S24 in 0.5-xlipse13, and upstream lists AMD's drivers as hanging on it, but not Samsung's, which shares AMD's code. Samsung's is on the list now. |
| A pipeline that can read its own picture is marked so when it is made | The pin sets this per draw (`VK_EXT_attachment_feedback_loop_dynamic_state`) and leaves out reads through argument buffers. The proven series marks the pipeline, reads through argument buffers included. |
| A pass ends before such a read | The pin puts a barrier inside the pass instead (`VK_KHR_dynamic_rendering_local_read`). It is faster, so Faster GPU paths turns it on; off is the proven way. |

Which of the three draws the noise is a reasoned guess until the S24 runs it. The device line in
`gpu-host.log` says which form ran: `pipeline_libraries=false loop_static=true loop_restarts=true`
is the safe one. `XLIPSE_STATIC_LOOP=0` in `files/gpu-host.args` (`--env`) goes back to the pin's
per-draw form for a comparison.

- Checked on an RTX 3050 with `XLIPSE_STATIC_LOOP=1`, Faster GPU paths off and on: the 91 drawing
  tests that read their own pass draw what upstream's form draws. Ten of upstream's tests also
  count barriers and enables and expect the pin's; those counts differ on purpose. This says the
  recording is right, not how Samsung's driver takes it.
- On Android the GPU library takes Samsung's Xclipse driver and no other.
- Faster GPU paths did nothing on the December series: no code read it any more. It has a use again.
- gpu-host is upstream's now. Xlipse's copy had fallen behind the kernel it talks to, and lacked
  frame pacing, on-screen times and the hidden-display gate.
- The Apple logo: the splash waited for frames of the CPU's panel link, and the S24's come over the
  GPU's display link, so it stayed until iOS had finished starting. It now ends at the first frame
  of either link, counted from the boot's own start.
- The boot chime plays as the splash gives way to that frame, once a boot, on iOS, iPadOS, watchOS
  and macOS.
- The license line is back on the source files a clean-up had taken it from.
- `gpu/patches` keeps upstream's file names and `series`; Xlipse's own patches are the last ones.
- Guest parts still come from the v0.5, v0.7.1 and v0.9 APKs, so v0.12's SIM card status, screen
  mirroring encoder and controller feedback, which need its APK's parts, do nothing yet.

Version 0.12-xlipse45 (570).

## 0.12-xlipse46

45 ran on the S24: the Apple logo came with iOS's first frame, and the noise was still there.
`gpu-host.log` said why: `feedback_loop=false loop_static=false`. None of 45's change to the loop
had run.

- The S24's driver (24.3.9) offers `VK_EXT_attachment_feedback_loop_layout`, and neither
  `VK_EXT_attachment_feedback_loop_dynamic_state` nor `VK_KHR_dynamic_rendering_local_read`. The
  December series wants all three before it uses the loop. Without them it draws every pass through
  render pass objects with input attachments, a path the Xclipse had never run: the proven builds
  log `feedback_loop=true`. This is true of every December build, the earlier test builds included.
- On Samsung's driver the loop now needs its layout alone, which is all the form marked at the
  pipeline's make uses. A test holds that decision to the S24's list of extensions. 45's checks ran
  on an RTX 3050, which offers all three.
- The barrier inside a pass needs local reads, so Faster GPU paths leaves passes as they are on a
  driver without them, the S24's among them. There it only changes the priority of the threads that
  compile pipelines and keeps unused surface shapes longer.
- The boot chime plays 4 seconds after the Apple logo appears.

Version 0.12-xlipse46 (580).

## 0.12-xlipse47

46 drew cleanly on the S24 and stalled while swiping. A 50 second recording of swipes and app
openings, scanned frame by frame, and the touch-to-frame times were compared for each change on the
S24 itself. Stills are not enough: a form that looked clean in four of them drew noise in the
recording.

- 46 gave every image the feedback loop usage, which takes the driver's compression away, so the
  GPU moved far more memory. Passes on Samsung's driver now read their own pixels as input
  attachments, and a colour image with its own memory leaves the loop usage out and stays
  compressed. An image placed in a heap keeps the usage: with compression, Core Animation's heap
  images, whose bytes meet, draw noise in the dock, icons and opening apps. That was the noise of
  44 and 45. Naming every access in the barriers, copying by blit, or another layout for the copy
  did not change it.
- The device line in `gpu-host.log` is now `feedback_loop=true render_pass_inputs=true
  pipeline_libraries=false loop_static=true`.
- "Xclipse GPU paths (experimental)" is gone. It turned Core Animation's precompiled pipelines on;
  one of them, `buffer_image_blit_frag_lph`, needs two dual-source attachments and the Xclipse has
  one, so iOS restarted every time. The other half of the switch, SwiftUI's drawing on the GPU, has
  been on without it.
- Shizuku was never found: its provider still had the name `dev.idroid.panel.shizuku`, and Shizuku
  looks for the app's package name. Direct Root was only accepted while the Wi-Fi link ran, and
  Settings said "no root access" before root had been asked for. Both show as active on the S24
  (Shizuku 14 and Magisk 30.7).
- `IOSurfaceRoot` answers selector 58, which iOS calls about 12 times a frame and logs each refusal.
- Checked on an RTX 3050 with `XLIPSE_STATIC_LOOP=1`: the drawing tests draw the same pictures. 12
  of upstream's also count loop reads and copies, and those counts differ on purpose.

Slow page drags on the S24, in GPU cycles a frame: 6.3 to 7.2 million with 46's form, 5.8 to 6.7
with this one, so about a tenth less. Compare cycles and not frame rates: at thermal status 4 the
S24 holds the GPU to between 250 and 800 of its 1095 MHz, and that alone moved the same drags
between 26 and 92 frames a second. Going home holds gaps to 17 to 50 ms; opening Settings still
has one of 75 to 242 ms while it moves, not explained yet. A gap about a second after a tap is only
a still screen. In one of the first test builds iOS showed no picture for 77 seconds on the first
start; five starts in a row of the final build, two of them after an install, did not repeat it.

Version 0.12-xlipse47 (590).

## 0.12-xlipse48

iOS on the S24 was smooth when the phone was cool and got slower the longer it ran. This release
merges iDroid's main branch to `3c04cea3` (285 commits after `648bf35b`) for the work aimed at that,
and adds changes of its own.

Ten minutes on the S24 without a break (nine apps in turn: open, scroll, home, four page flicks),
from 34 °C skin, 47 against 48. Moving frames only: gaps of 150 ms and more, and the 100 ms steps of
the Clock icon's second hand on a still screen, are left out.

| | 47, minutes 0 to 3 | 47, 6 to 10 | 48, 0 to 3 | 48, 6 to 10 |
| --- | --- | --- | --- | --- |
| Page flicks | 58 fps | 36 | 67 | 66 |
| Scrolling | 62 | 42 | 75 | 74 |
| Opening an app | 63 | 43 | 64 | 63 |
| Going home | 48 | 37 | 62 | 65 |
| Hitches over 40 ms in a scroll | 6.5 | 13.6 | 2.5 | 2.9 |

47 reached 44.5 °C in 90 seconds, was held to 315 MHz on the GPU for a while and to 1.25 GHz on the
fast cores from the fifth minute, with 218 iOS processes and 201 s of memory stall
(`/proc/pressure/memory`, some). 48 ended with 143 processes, 39 s of stall and 2.1 to 2.6 GHz.
Dragging pages straight after it, at thermal status 4: 105 fps; at status 3, before it: 109 to 121.

| Change | Source | Why |
| --- | --- | --- |
| A suspended app's threads really stop | #4655 | They kept running, so each app opened added load. |
| Suspended apps are closed under swap pressure, the oldest first | #5129 | At swap over 40% of memory and under 35% free the three newest stay, once each has been suspended for a minute. An S24 that has run for a while is in that range. |
| Idle daemons and extensions end | #5150, #5158, #5168 | Memory that nothing used. |
| Path and dyld caches, ulock fast paths, launch boost, no eventfd call for an unwatched kqueue | #5179, #5192, #4964 | Busy kernel calls. |
| `oom_score_adj` by kind of process: 0 for the core, 200 for the app in use, 300 daemons, 500 extensions, 600 suspended apps | part of open PR #4871 | Android's own killer took any of them. Its shedding is left out: #5129 does that. |
| A write to a held page is tried again once, not for two seconds | open PR #5193 | A stall. |
| An ended workqueue thread gives its place back, and the manager's flag with it | after open PR #5188 | The count only grew. The PR also frees the thread's record, which other threads may still wake; left out. |
| Idle daemons are not shed under swap pressure while iOS is shown, on hosts under 9 GB (`swap_pressure_policy`, after #5129) | here | 7.4 GB with Samsung's own apps is always under 22% free with swap over 45%: the first build of 48 closed 147 daemons in four minutes, 40 of them two or three times, as launchd started them again. |
| The four providers named `dev.idroid.panel.*` are `dev.xlipse.panel.*`, as is the package macOS's scrcpy command starts | here | Android refuses two apps with one provider name. `WatchSettings` asks for the package's own name and would have failed. |

Left out: #5195 (core tiers; Xlipse has its own), #5019 (drains a process's locks before it is
killed; it rewrites the lock every kernel call takes and has not run on a phone), #5185 (fewer
framebuffer fetch restarts; made for a newer `metal2vulkan` pin and measured on an Adreno), #4927
(LTPO votes), #5029 (inside iOS's parts). `gpu/patches` and `gpu/sources.lock` are 47's, so the
driver is 47's file.

Checked on the PC: 64 of the 68 Java tests pass, and the other four stop on Windows' file names and
modes; the translations, the Go tests' build but for one that did not build in 47 either, and the
host Python tests that need no Android device pass, except `test_link_numbers.py`, which looks for
comments, and `test_network_transport.py`, which stops on Windows. The kernel's own tests compile but
for two that 47 could not compile either; the other 110 (without the Vulkan adapter's) pass on the
S24. The stress recording (1,156 frames) has no noise.

The README, the known issues, the docs and the bug report form are Xlipse's own and name Xlipse. In
the app the About page no longer links to iDroid's website, and shared logs name Xlipse. Internal
names (`dev.idroid.panel`, `IDROID_*`, guest paths, log tags) stay: guest data and iDroid's prebuilt
parts depend on them.

Tried and left out: 60 Hz from thermal status "moderate" up (the S24 is there within a minute, and
the owner wants 120), and `--rcv-spin` 0 and 40 in place of 200. A profile of backboardd in a swipe
has 36% of its samples in `spin_for_change`, but without it frames were no faster and the whole
phone used no less CPU (two runs each, at 45 °C).

Version 0.12-xlipse48 (600).

## 0.15-xlipse49

iDroid's main branch to `416b5ad4` (v0.15.2), 514 commits after 48's base, and 51 pull requests that
were still open there. Package and version as before: `dev.xlipse.panel`, 610.

| Change | From | Why |
|---|---|---|
| The setup guide, Settings and every dialog are drawn with Compose | iDroid main | The new look. Xlipse keeps its chip check, its start menu (now in the same look) and its links. |
| iOS 18.6.2, a second iPhone beside the one with 27.2.1, with its own apps and data | iDroid main (#6238, #6368, #6392) | iDroid measured Control Center at 89 frames a second instead of 28 on a Pixel 6, and no difference on a phone that already holds 120. It starts and runs on the S24, by its owner's word; frame rates are not measured. Its brightness slider did nothing at first: 18 looks for the panel's curve on the backlight driver, and sends each step as `brightness` beside `backlight-level`. Both are handled, and the S24's screen follows a drag from 0.98 to 0.35. Bluetooth, CarPlay, the watch, AirDrop, packages and the Dynamic Island stay with 27.2.1. |
| iOS and the GPU host ask for every CPU as they start (#6399) | open | A vendor can hold an opening app to a few cores, and what it starts then keeps that for as long as it runs. `was started on N CPUs, runs on M` in the logs says when it happened. |
| iOS starts with the package environment installed | iDroid main, found here | See below. |
| Both driver sources at iDroid's pins: `reims-vgpu` `54088c08`, `metal2vulkan` `9d1c797c` | iDroid main | iDroid's own code now covers most of Xlipse's old patches. What is left is one commit in `metal2vulkan` and five in `reims-vgpu`. |
| SBWC switch (Settings, Display and graphics; on) | here | `XLIPSE_SBWC` in the direct presenter: on, the picture's buffers carry the usage flags the Vulkan driver gives for compressed images, off, they do not. Measured on the S24 (Android 15): the driver gives none, so the screen's buffers are uncompressed either way. |
| One refused picture no longer hides the whole screen | here | iDroid's v0.15 kernel hid iOS's layer the moment the GPU host refused a picture (`the present of surface N was answered 3`), which showed as a black flash. The last picture stays, and the layer hides after 100 ms of refusals. |
| A program that iOS starts again at once is not closed again for memory | here | The wallpaper's process was closed and started six times in three minutes on the S24. |
| RADV as a driver choice (experimental, never chosen by itself) | [radv-xclipse](https://github.com/JimVulkan/radv-xclipse) 2.0.0 | See below. |
| Twelve GPU pull requests: #6371, #6381, #5571, #5572, #5634, #5878, #5996, #6216, #6224, #6253, #6284, #6340 | open | Shaders are loaded in the order they are drawn, idle GPU memory goes back after 2 s, lost devices are reported. |
| iOS background threads stay on the efficiency cores (#6331), a parent maps the shared cache for its child (#6207), frame timing kept when a notice arrives early (#6361) | open | The phone's fast cores for what is on the screen, and quicker app launches. |
| The Dynamic Island clears the S24's camera and edge (#6184), edge strips for Android (#6274, off) | open | |
| iOS pauses when headphones are pulled (#5313) and some twenty small repairs | open | |
| CarPlay's Bluetooth window (#6379, #6404), a default route on phones with IPv6 links (#6407), visionOS no longer restarts by itself (#6382); for macOS: `passwd` (#6374), terminals over SSH (#6375), video decoding in other apps (#6377), DMG files (#6378), chosen ports open to the local network (#6376, off) | open | |

**iOS stuck at the logo with Sileo on.** 48 wrote the packages' own background jobs into the cache
iOS's `launchd` starts from, under `/System/Library/LaunchDaemons/dev.idroid.package.`. `launchd`
reads it before anything else, so one job it cannot start is enough to stay at the logo, and the
cache kept the entries. Which job it was has not been proven: there was no log from the phone. Every
start now takes those entries out, with packages on or off, and none are written any more. Packages
are installed from inside a running iOS (Settings → Packages), and a broken one can no longer stop
the start through that cache. A Sileo of 48 shows as an older bootstrap with a button to delete it. Measured on the S24: Irisin
(RootHide, OwnGoal and tweaks off) installs in under 25 seconds into `.jbroot-*`, leaves `launchd`'s
cache as it was, iOS starts with it, and it opens. Where 48's `/var/jb` is already gone, its Sileo
icon stays. Tweaks and the uninstall button have not been tried there.

**Faster GPU paths** now only allows barriers inside a rendering, for a driver with
`VK_KHR_dynamic_rendering_local_read`. Samsung's on the S24 has none, so the switch does nothing
there. `XLIPSE_GPU_FAST_MASK` and `files/gpu-fast-mask` are gone.

**RADV.** Built for Android with the NDK and loaded through libadrenotools, as iDroid does with its
other drivers. Its authors warn that the kernel's GPU driver can lock the phone up when GPU memory
runs over. So: iOS only, off, with a warning in Settings, and a start that does not reach the Home
Screen goes back to Samsung's driver.

Found in the merge and repaired: root chosen by hand did nothing while the Wi-Fi link was off, the
hints for Shizuku and root were gone, and 95 translated texts said iDroid.

Left out: #5299 (rewrites kevent, against Xlipse's own), #5794 (a 120 Hz ceiling), #6208 (no effect
with pointer authentication), #6236, #6237, #6239 (replace the allocator in iOS's processes, not
proven), #6296 (for tile-based GPUs), #6010, #6130, #6176, #6177, #6179 (guards for cases the S24 does
not have), #5116 (a test), and the patches inside iOS's own parts (#5409, #5570, #5624, #6023),
which need Xcode. Also #6387 (gets around the App Store's protection) and #6365, which
goes with it, #6398 (takes over Android's gestures with root, not tested by its author), #6369 (macOS
Bluetooth, 4,000 lines in the code iOS's Bluetooth uses), #6373 and #6380 (half of each is inside iOS),
and #6400 (MediaTek).

Checked on the PC: the kernel, the app, the helpers and `gpu-host` compile. 64 of the driver's 67
decision tests pass and the other three want a Vulkan validation layer. In the mode the S24 uses the
picture is right in every test of reads from a pass's own target; the tests of the pass's path count
differ there, as they should. 99 of 130 Java tests and 81 of 120 Python ones pass; compared with
the tree before v0.15.2 the rest fail there too, for want of a real Android, of a Linux file
system or of a module.

Version 0.15-xlipse49 (610).

## Build

```
python scripts/build-xlipse.py
```

This needs:

- the Android SDK (platform 36), an NDK (r27 or later), a JDK, Go and Gradle (the wrapper, or
  `GRADLE=` a local one);
- Rust: the toolchain `work/src/reims-vgpu/rust-toolchain.toml` names, with the
  `aarch64-linux-android` target;
- `build/upstream/iDroid-v0.15.2.apk` (downloaded when missing) for the parts that run inside iOS;
- `work/src/reims-vgpu` and `work/src/metal2vulkan`, with `gpu/patches` applied and nothing
  else changed: `scripts/gpu-sources.sh`. The build stops if either tree is not at
  `refs/idroid/applied`;
- for RADV, `build/radv/libvulkan_radeon.so`, its `NOTICE.txt` and `work/src/libadrenotools`.
  Without them the package has Samsung's driver alone.

The output is
`build/xlipse/xlipse.apk`, signed with `build/xlipse.keystore`. Keep that file: later builds must be
signed with the same key to install over this one.

## Install

1. `adb install build/xlipse/xlipse.apk`, or copy the APK to the phone and open it.
2. Go through setup as for iDroid. It is a new app, so it downloads and prepares the firmware again
   (or pick a local IPSW). Its iOS system is separate from the official app's.
3. Don't run the official iDroid at the same time: both use the same display link socket. Force-stop
   one before you open the other, or uninstall the official app once Xlipse works.
