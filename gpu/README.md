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

### Vulkan adapter

To include the adapter without building Mesa, use these GPU build steps before
`scripts/build-apk.sh`. The `driver` target also includes the adapter.

```sh
scripts/gpu-sources.sh reims-vgpu metal2vulkan libadrenotools
scripts/build-gpu.sh lib bundle host shim
```

For a phone, setup and boot try each driver at the normal floor first. If none
qualifies, the app retries the system driver with `M2V_SMALL_FLOOR=1` and
`gpu-host --adapt`. On success it passes `--gpu-not backboardd` to ikernel.
The CPU compositor needs the same standard-gamut PNG snapshots in this mode
as in services-only mode.

On Vulkan 1.1 and 1.2, the adapter implements the Vulkan 1.3 operations used by
metal2vulkan through extensions or equivalent older commands. Device creation
still checks features such as buffer device addresses, timeline semaphores
and descriptor indexing, and the small floor still needs 512 invocations per
compute workgroup. A version number alone cannot establish compatibility.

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

All three take `IDROID_TARGET`: with `app`, `boot-wait.sh` has the app boot its own
system anew (the frame log, and the panel link on TCP for `scripts/panel.sh`, through
`files/ikernel.args`, for that boot), and the other two read the app's log and processes.

`drag.sh` prints ikernel's swaps a second and the frames on the glass. It needs root on
the phone, and its coordinates are one phone's. It saves overlapping snapshots of the
panel layer's SurfaceFlinger timestamps in `build/gpu/latency.txt`. Run
`python3 gpu/perf/present.py build/gpu/latency.txt` to measure them again. The rate is
the number of intervals from the first new frame to the last divided by their span,
including stops between swipes. The first presentation of a ready buffer counts once,
as does a refresh. A changing period or a lost window invalidates the run. This measures
presentation cadence. Timing from finger down to lift also needs the input timestamps.

Run `python3 gpu/perf/gaps.py build/gpu/latency.txt --min-ms 50` to count gaps at least
50 ms long and locate the five longest. The offsets start at the first presentation.
The final timestamp is the next frame's actual presentation in nanoseconds. Its
ready-to-present time can start before the gap. It is unknown when several buffers
share that refresh or the reported ready time follows presentation. Those frames still
count towards cadence. A pause between gestures also produces a gap, so compare with
the input or rendering trace before attributing one to the GPU.

For a sustained 120 Hz check, keep the app in front, confirm the actual period in each
snapshot (about 8.33 ms) and keep the same guest size and scale across builds. Record the
temperature at both ends. Compare a drag between pages separately from a drag past the
first page, where Today and its widgets also appear.

On Android 12 and later, a phone's single-finger drag past touch slop can wait for
SurfaceFlinger to commit the preceding buffer. Only the display listener waits, for
at most one refresh, when the guest and display rates match at 90 Hz or above. Each
move renews this policy for 40 ms without extending a pending wait. A flick at lift
gets the existing half-refresh limit. A new touch or another finger cancels the wait.
Compare ready-to-present time as well as frame rate when testing the policy. That
interval excludes the input, guest and rendering work before the buffer became ready.

Things that make the numbers lie: a system just booted (busy for minutes); a warm phone
(it holds its processors' clocks down); a vendor that caps the refresh rate (MIUI: 60 Hz
at night, and 60 Hz whenever the screen is not being touched through Android's input).

For a root-free run with the app's own GPU host, open the first Home Screen page
in portrait. Run `gpu/perf/app-drag.sh` to drag toward the next page or
`gpu/perf/app-drag.sh widgets` to drag toward Today View. Return to the first
page before each run. The script checks focus before each swipe and drags six
times each way. It skips the first display interval, which can include idle time,
then reports frames delivered to the app divided by elapsed sample time.
Where SurfaceFlinger reports presentation timestamps, the script also prints
the rate and median and 95th-percentile frame gaps from the end of the run (up
to 127 gaps). These are the frames Android presented on the panel layer.
The compositor's render passes per posted command buffer, GPU time per
completed buffer, and mean swap wait and copy times come from separate log
intervals that can overlap the start and end of the run.

Without root, `gpu-host`'s log counts the frames the window sent to the app's layer each second
(`the display: N frames to the app`), and `adb shell input swipe` drags
(the Pixel 11 Pro says how).

`gpu-host -v` (the default) logs once a second per client its calls and the GPU's time,
and each second's frames from the compositor's swap to the window's picture (the frame hint);
`HOST_FLAGS=--trace` a line per command buffer; `kill -USR1` of the host dumps its rings
and queues to its log. In the line of calls, `asleep for completions` is no load and no
stall by itself: the process's completion thread sleeps in that call (`4/0x107`) until a
command buffer completes, so it takes about a second of every second at any frame rate.
`--no-frame-hint` runs the host with no performance hint session
(`gpu/host/frame_hint.hpp`), which keeps the CPUs of the host's threads fast while frames run
long: compare the two on a phone whose governor holds its CPUs slow.

`gpu-host --env M2V_TRACE_PASSES=16` samples one in 16 Metal command buffers. The
`m2v-passes` line on retirement gives CPU recording, commit, scheduling and retirement
times, GPU start and duration, then render encoders (`R`) and compute dispatches (`C`).
Times are in nanoseconds. Without calibrated command-buffer timestamps, `start=? ns=?`
leaves the per-pass durations available from their own query pairs. A missing pair
shows `?` for that interval. Each colour lists its slot, texture index, format, storage,
Metal load and store, then initial Vulkan load and store numbers. For example
`DontCare+DontCare>1+0~6@0` means clear and initially store, final discard mask 0x6
(slots 1 and 2), no interruptions. The mask and interruption count apply to the whole
render encoder. Each interval includes preceding GPU stalls. A sample fits 256 intervals
and reports truncation. Leave the variable unset for frame-rate comparisons.

`--trace-draws` is `--trace` with each render pass opened up: the fragment function of
every pipeline the pass sets, with `*N` for the draws made with it, the scissors, the
fragment textures and every colour attachment. A pass reads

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

## Two-plane textures and buffer copies

The runtime renders into `RGB8_444_2P` and `RGB8_420_2P` through an `RGBA16Float`
image allocated on first use. For [4:2:0](https://github.com/steelbrain/metal2vulkan/pull/57),
the store writes the green plane at full size and averages blue and red over each
2 × 2 group for the other plane. A render target of `RGB8_420_2P` needs even
dimensions. The converted `YCBCR8_420_2P`, `YCBCR8_444_2P` and `YCBCR10_420_2P`
formats also render through a float image. A store converts its colours back
to the planes using the texture's range and matrix. On Adreno 840 the [integer conversion
fix](https://github.com/steelbrain/metal2vulkan/pull/55) covers reads, nearest samples
and gathers. Linear filtering uses the device's plane samples.

Photos requests `ShaderRead | ShaderWrite | RenderTarget` on a two-plane photo.
Camera requests `ShaderWrite | RenderTarget | PixelFormatView` on an `RGB8_420_2P`
target. The [texture keeps the declared usage](https://github.com/steelbrain/metal2vulkan/pull/60).
Its planes support reads. A shader write through a slot still lacks a storage
element. A converted 4:2:0 texture of odd width or height can be created and read,
but the runtime refuses a render pass into it.

For a WebKit mask that multiplies an `RGB10A8_2P_XR10` destination, the
[fixed-function blend](https://github.com/steelbrain/metal2vulkan/pull/58)
clips the mask to `[0, 1]`. Where the device orders colour attachment reads,
iDroid multiplies in the fragment shader to preserve the wider range.
With destination codes `(512, 256, 984, 191)` and a mask of
`(1.25, 0.25, -0.25, 0.5)`, that path on Adreno 840 and native Metal on M4 Pro
both produced `(544, 352, 234, 96)`. The alpha plane blends separately.

When host pages need a copy, binding a vertex or fragment buffer syncs the
whole buffer, including the bytes before the binding offset. A draw marks
only the active pipeline's writable slots for writeback. Upstream's
[block check](https://github.com/steelbrain/reims-vgpu/pull/273) can also
rule out writes to an entire block. The first writable use of each 4 KiB
chunk still needs a snapshot even when the bytes match.

A `replaceRegion:` upload through a staging buffer can return before the GPU
finishes the blit. With `COMMIT_ORDER` and `SURFACE_ORDER`, the copy queue
signals its timeline and each other queue waits on the GPU for the latest
published upload. Commit order alone let a concurrent `metaltri` reader on
Adreno 840 see the previous pixels. The bundle waits for completion on the
CPU for readback, shared exports, reserve reuse and uploads it cannot publish.

A `set_bytes` copy read as a 64-bit integer exposed a separate compiler issue on
Adreno 840. See [splitting a 64-bit integer on Adreno 840](../docs/gpu/adreno-integer-words.md)
for the two Vulkan operations that separate the words without losing bits.

On Linux and Android the completion thread can wait on a submission's
`SYNC_FD` and a host wakeup `eventfd`. This avoids busy polling in some
drivers' timeline waits. The thread uses the timeline wait when it needs to
watch event semaphores or the device cannot export a fence for that submission.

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

The runtime's `one_path` source check also runs under `cargo test`. In this series
it reports the existing Qualcomm and ARM driver checks and the `M2V_DUMP_SPIRV`
diagnostic in pipeline creation. Upstream requires a single path selected by
Vulkan capabilities. Keep the driver workarounds separate from changes submitted
upstream. The device-specific reasons are recorded in [GPU notes](../docs/gpu/README.md).

## Licenses

reims-vgpu and metal2vulkan are their authors', each under the GNU GPL version 2 or later or the
GNU LGPL version 3 or later, at the user's choice. The patches here are changes to them and carry
their licenses. `gpu-host` includes reims-vgpu's wire and kext headers and links its library.
