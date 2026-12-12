# Xlipse: iDroid v0.5 for Exynos phones with an Xclipse GPU

A personal build based on iDroid v0.5 (branch `xlipse`). It runs only on Samsung Exynos chips with an
AMD-based Xclipse GPU (Exynos 2200, 2400/2400e, 2500, 2600). The setup guide shows a red "Chip"
item on any other phone. It installs as its own app (`dev.xlipse.panel`, named "Xlipse"), next to the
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
11% free memory, a usual level on an 8 GB phone running iOS, so the Home Screen had none. PR #510
(cached pipeline refusals). It answers with a sequence number nothing is posted
for, which could not be checked without a device, and the log shows only 3 refusals.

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

## Build

```
python scripts/build-xlipse.py
```

This needs:

- the Android SDK (platform 36), an NDK (r27 or later), a JDK and Go;
- Rust: the toolchain `work/src/reims-vgpu/rust-toolchain.toml` names, with the
  `aarch64-linux-android` target;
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
