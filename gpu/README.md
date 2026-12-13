# Hardware rendering on the Xclipse

iOS draws with Metal. In Xlipse, Metal's commands are carried out by the phone's Xclipse GPU
through Samsung's Vulkan driver, with [reims-vgpu](https://github.com/steelbrain/reims-vgpu)
(a paravirtual Metal device) at both ends and
[metal2vulkan](https://github.com/steelbrain/metal2vulkan) translating Metal's shaders and state
to Vulkan's:

```
iOS process                          ikernel                    gpu-host (Android process)
  Metal                                the accelerator's          the device: libreims_vgpu.so
  reims-graphics.bundle  -- IOKit -->  user clients       --->    Metal's commands on the Xclipse
  (the Metal driver)                   kernel/gpu.cpp     socket  (metal2vulkan), the display
```

- **The bundle** (`reims-graphics.bundle`) is reims-vgpu's guest Metal driver, built for iOS and
  put into the root at `/System/Library/Extensions`. iOS's Metal loads it for the accelerator
  service ikernel's registry shows (`RgfxAccelerator`).
- **ikernel** carries the bundle's calls as they are (`kernel/gpu.cpp`, `gpu_link.h`) to the host
  over a socket (`--gpu SOCKET`), and maps the memory the host grants.
- **gpu-host** (`gpu/host`) holds the library's graphics device: the control ring, the region's
  blocks, contexts, shared events. It also shows the frames: each swap's surface is drawn into an
  AHardwareBuffer that goes straight to the app's layer (`kernel/display_link.h`), with no copy.

## The Xclipse

The Xclipse is AMD's RDNA graphics in Samsung's Exynos chips. Xlipse is built and tested on the
Xclipse 940 (Exynos 2400, Galaxy S24), on Samsung's own driver. What the translator uses of it:

| Xclipse 940 offers | Xlipse uses it for |
| --- | --- |
| `VK_EXT_attachment_feedback_loop_layout` | Metal's framebuffer fetch (`[[color(n)]]`): Core Animation's compositor reads the colours it draws into in place, in one render pass, with no extra subpass or copy |
| the feedback loop, again | XR10 blends that Vulkan's fixed-function blending cannot do (WebKit's `RGB10A8_2P_XR10` and `BGR10_XR` targets) run in the fragment shader over the target's own read (`metal2vulkan/0042`) |
| `dualSrcBlend`, `logicOp` | Metal's dual-source blends and logic operations, as Metal does them |

It has no pixel interlock and no rasterization-order attachment access. A fragment function in a
raster order group runs without the interlock there, unordered between the overlapping fragments
of one draw (`metal2vulkan/0043`): exact for Core Animation's in-place copies, whose fragments do
not overlap. Before 0038 that pipeline was refused, and backboardd aborted at every start.

The validation profile `amd-780m-radv` has the same shape of features as the Xclipse 940, so the
translator's tests on it stand in for the phone.

## What is where

| Path | What |
| --- | --- |
| `gpu/patches/` | changes to the two upstream sources, a series of patches for each against one commit, one change a patch: `reims-vgpu/` (the library's Android port, its Android window, the bundle's iOS changes) and `metal2vulkan/` (the Xclipse's optional features, the XR10 blends, raster order groups without the interlock). `reims-vgpu/prepare.sh` runs `android-as-linux.py`, the mechanical first step of the port, before the series ([The patches](#the-patches)) |
| `gpu/sources.lock` | the upstream sources and the commit of each the patches are against |
| `gpu/host/` | `gpu-host`, its display output and its performance hint session (`frame_hint.hpp`) |
| `gpu/bundle/compat/` | what the iOS SDK lacks for the bundle's build: a few headers, and the link stub of the private IOGPU framework |
| `gpu/record/` | `record-device.c` writes what a driver reads of a device before it opens a context (ikernel `--gpu-record FILE` answers the bundle from such a record, with no host) |
| `gpu/tests/` | tests run on the phone |
| `gpu/perf/` | frame rate measurement |
| `gpu/env.sh` | paths and the NDK's compilers, sourced by all of these |

The sources themselves are not in this repository: `scripts/gpu-sources.sh` clones them into
`work/src` (ignored) at the pinned commits and applies the patches. Work on them there, in
commits; `scripts/gpu-sources.sh save` writes the commits back to `gpu/patches`.

## In the app

`scripts/build-xlipse.py` builds the library, its compile helper and `gpu-host` from these
sources and packs them as native libraries (`libreims_vgpu.so`, `libreims_vgpu_compile.so`,
`libgpuhost.so`), the one way an app may run a program. Opening the app starts the host as a
process of the app, puts the bundle into the root and boots iOS with the GPU
(`app/src/.../Gpu.java`). Nothing runs outside the app's sandbox.

Settings has two switches for the GPU:

- **iOS frame rate**: Fastest, the panel's highest rate, or Steady 60, iOS as on a 60 Hz phone.
- **Xclipse GPU paths**: on, iOS starts with Core Animation's precompiled pipelines and SwiftUI's
  RenderBox on the GPU, through the feedback loop. If backboardd's pipelines are refused twice in
  a boot, the app turns the switch off by itself, says so, and restarts iOS on the safe paths.

The host's log is `files/gpu-host.log`; the previous boot's is kept as `gpu-host.prev.log`, and
both are in the shared logs. An empty file `no-gpu` in the app's `files` directory boots iOS on
the CPU.

## The development boot

```sh
scripts/gpu-sources.sh          # work/src/reims-vgpu, work/src/metal2vulkan
scripts/build-gpu.sh            # build/gpu: dist (the library), bundle, host
scripts/build.sh                # ikernel
scripts/boot-gpu.sh             # iOS as adb's shell user, with the GPU (scripts/boot-gpu.sh stop)
```

`boot-gpu.sh` expects the phone as `scripts/boot.sh` leaves it (the root file system in
`/data/local/tmp/idroid/root`, the registry, a Data volume). What it switches off, and why, is in
the script.

## Tests

```sh
scripts/build-guest.sh                                  # tests/guest: metaldev, metaltri, metalsurf, metalblur, metalfetch
scripts/test-gpu.sh /usr/local/bin/metaltri             # a triangle and a compute pass, read back
scripts/test-gpu.sh --record FILE /usr/local/bin/metaldev   # a device object from a record (build-gpu.sh record)
scripts/test-gpu.sh --script gpu/tests/regress.sh       # ikernel's tests with a host beside them
scripts/test-gpu.sh --script gpu/tests/stress.sh        # several at once, one killed in flight
scripts/test-gpu.sh --script gpu/tests/kill.sh          # killed at points of its run
```

`test-gpu.sh` runs a program with a host of its own (its own socket and directory) beside whatever
system runs on the phone. `gpu/tests/lib-tests.sh` runs the library's own tests on the phone.

`tests/guest/metalfetch.m` is the attachment-read test: a fragment function that reads the colour
it draws into (`[[color(n)]]`), checked pixel by pixel against what Metal leaves. Its arguments
shape the pass after the one Core Animation composites in:

```sh
# metalfetch [WIDTH HEIGHT [FORMAT [CELLS [ROUNDS [HEAP [THREE [SURFACE [SHORT [OVERLAP [PLAIN [MIXED [NOSEED [BLEND [READ0 [TILES [DRAWS]]]]]]]]]]]]]]]]
scripts/test-gpu.sh /usr/local/bin/metalfetch 512 512 115 4 2                                  # the plain shape
scripts/test-gpu.sh /usr/local/bin/metalfetch 1170 2532 80 10 2 0 1 1                          # three attachments, over a surface
scripts/test-gpu.sh /usr/local/bin/metalfetch 256 256 80 4 3 0 1 1 0 0 1 0 1 0 1 4             # READ0 + TILES: overlapping primitives
```

The translator's own tests run on a computer (`cargo test -p metal2vulkan` in
`work/src/metal2vulkan`); `scripts/test-gpu-patches.sh` checks that the series applies and that
each commit compiles by itself.

## Measuring frame rates

```sh
gpu/perf/boot-wait.sh           # boots with --log frames, opens the app, unlocks
gpu/perf/cpu.sh                 # until it shows the system quiet (a few minutes)
gpu/perf/drag.sh                # Home Screen pages; `drag.sh settings` scrolls Settings
```

`drag.sh` prints ikernel's swaps a second, the frames on the glass, and Samsung's GPU clock and
load (`/sys/kernel/gpu`). It needs root, and its coordinates are one phone's. Without root,
`gpu-host`'s log counts the frames sent to the app's layer each second.

Things that make the numbers lie: a system just booted (busy for minutes), a warm phone (it holds
its clocks down), and Samsung's adaptive refresh rate when the screen is not being touched.

`gpu-host -v` (the default) logs once a second per client its calls and the GPU's time, and each
second's frames from the compositor's swap to the window's picture. `--trace` adds a line per
command buffer, `--trace-draws` opens each render pass up, and `--no-frame-hint` runs without the
performance hint session. In the app these go in `files/gpu-host.args`, one per line.

## Finding out what happens

- `kill -USR1` of the host dumps its rings, queues, each buffer's operations, the display's
  events and the surfaces into its log; `-USR2` every thread's frames.
- `adb shell kill -30 PID`: a guest process's threads, into ikernel's log
  ([docs/development.md](../docs/development.md)).
- `HOST_ENV='REIMS_VGPU_LOG=warn,reims_vgpu::trip=debug'`: the library's own times for each
  stage of a command buffer.
- `ikernel --log frames`: besides the swaps, the calls made to the host a second, with their time.
- A refused pipeline is logged by the host as `pipeline refused: client N PROGRAM, render pipeline
  NAME`, with the translator's reason just before it.

## What does not work yet

- `cameracaptured` gets no GPU and compressed images are off.
- With the Xclipse GPU paths off (the default), Core Animation's precompiled pipelines are off and
  SwiftUI's RenderBox draws on the CPU.
- Core Animation's compute blurs are switched to render passes; the backdrop's capture and the
  variable blur still run as kernels.
- Video in Safari: two-plane render targets are only partly translated.

## The patches

`gpu/patches/NAME/` is a series of changes to one upstream source: `NNNN-subject.patch`, each one
change with its reason (`git format-patch`'s, applied in order by `git am`). In `work/src/NAME`
the series is the branch `idroid`: the pinned commit, then what `prepare.sh` does to it where
there is one, then a commit for each patch. `refs/idroid/base` names the commit the series starts
after.

```sh
scripts/gpu-sources.sh          # says whether each working copy matches its patches; applies them
scripts/gpu-sources.sh save     # the working copy's commits -> gpu/patches/NAME (commit those)
```

- **A new change** is a new commit on `idroid`, its message saying what and why, with a
  `Signed-off-by:` line. Then `save`.
- **A change to an existing patch** goes into that patch's commit: `git commit --fixup=<its
  commit>`, then `git rebase -i --autosquash refs/idroid/base`. Then `save`.
- **A newer upstream commit:** change the source's line in `gpu/sources.lock` and run
  `scripts/gpu-sources.sh`. Where a patch no longer applies, `git am` stops at it: resolve it,
  `git am --continue`, and `save` once the series is through.

## Licenses

reims-vgpu and metal2vulkan are their authors', each under the GNU GPL version 2 or later or the
GNU LGPL version 3 or later, at the user's choice. The patches here are changes to them and carry
their licenses. `gpu-host` includes reims-vgpu's wire and kext headers and links its library.
