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

## Build

```
python scripts/build-xlipse.py
```

This needs:

- the Android SDK (platform 36), an NDK (r27 or later), a JDK and Go;
- Rust: the toolchain `work/src/reims-vgpu/rust-toolchain.toml` names, with the
  `aarch64-linux-android` target;
- `build/upstream/iDroid-v0.7.1.apk` (downloaded when missing);
- `build/guest-installer/idroid-installd` and `idroid-pkgclient` (`scripts/build-installer.sh`
  on a Mac, or Theos in WSL), `build/guest-location/idroid-location` (`scripts/build-location.sh`,
  or Theos in WSL) and `build/guest-sileo/jb.tar.gz` (`scripts/build-sileo.sh`);
- `work/src/reims-vgpu` and `work/src/metal2vulkan`, with `gpu/patches` applied and nothing
  else changed: `scripts/gpu-sources.sh`. The build stops if either tree is not at
  `refs/idroid/applied`.

The output is
`build/xlipse/xlipse.apk`, signed with `build/xlipse.keystore`. Keep that file: later builds must be
signed with the same key to install over this one.

## Install

1. `adb install build/xlipse/xlipse.apk`, or copy the APK to the phone and open it.
2. Go through setup as for iDroid. It is a new app, so it downloads and prepares the firmware again
   (or pick a local IPSW). Its iOS system is separate from the official app's.
3. Don't run the official iDroid at the same time: both use the same display link socket. Force-stop
   one before you open the other, or uninstall the official app once Xlipse works.
