# GPU notes

Notes on how Xlipse drives the Xclipse GPU. The build, the tests and the measurements are in
[gpu/README.md](../../gpu/README.md).

## The Xclipse 940 and the translator

The Xclipse 940 (Exynos 2400) on Samsung's driver has the attachment feedback loop
(`VK_EXT_attachment_feedback_loop_layout`), graphics pipeline libraries, extended dynamic state 3,
`dualSrcBlend` and `logicOp`. It has no pixel interlock (`VK_EXT_fragment_shader_interlock`), no
rasterization-order attachment access, no tile image and no dynamic rendering local read.

- **Framebuffer fetch** (`[[color(n)]]`) reads the attachment in place through the feedback loop,
  in the same render pass, ordered between draws. Fragments of one draw that overlap read
  unordered, which `metal2vulkan` notes as `UnorderedFetchWithinDraw`.
- **XR10 blends** that Vulkan's fixed-function blending cannot do run in the fragment shader over
  the target's own read (`gpu/patches/metal2vulkan/0037`). WebKit's GPU process draws into
  `RGB10A8_2P_XR10` and `BGR10_XR` targets with such blends; refused, it aborted and Safari's page
  went blank.
- **Raster order groups** run without the interlock, unordered within a draw
  (`gpu/patches/metal2vulkan/0038`). Core Animation's precompiled `inplace_copy_lph` puts its
  pass's attachments in a group; refused, backboardd aborted at every start with the Xclipse GPU
  paths on.

The validation profile `amd-780m-radv` has the same features as the Xclipse 940 for all of this,
so `cargo test -p metal2vulkan` on a computer covers the phone's case.

## When a pipeline is refused

`gpu-host` logs `pipeline refused: client N PROGRAM, render pipeline NAME` with the translator's
reason. A refused pipeline in backboardd stops iOS's screen; in an app, that app's drawing. With
the Xclipse GPU paths on, the app counts backboardd's refusals and goes back to the safe paths at
the second (`Gpu.feedbackRefused`, `MainActivity.watchBoot`).
