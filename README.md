# Vulkan 1.3 on the Mali-G52 (panvk from Mesa main)

Built 2026-11-24. **System-wide since root step 260 (run by Jordan 2026-11-24):** the build is copied to
`/usr/local` (staged in `mesa-panvk/stage-arm64`, prefix /usr/local), Ubuntu's panvk ICD is diverted, and
`PAN_I_WANT_A_BROKEN_VULKAN_DRIVER=1` + `GSK_RENDERER=ngl` are set for every login. Verified after the step:
vulkaninfo lists one Mali (1.3.368, Mesa 27.0.0-devel) plus llvmpipe. Steam (x86 under FEX): see
`../x86-mesa-panvk/README.md` (x86_64 installed, i386 held back by a 32-bit-only upstream bug).

## Use

    ~/Documents/AI_Projects/panvk13/panvk13 PROGRAM [ARGS...]
    ~/Documents/AI_Projects/panvk13/panvk13 vulkaninfo --summary     # apiVersion = 1.3.368

`panvk13` loads only the new ICD, sets `PAN_I_WANT_A_BROKEN_VULKAN_DRIVER=1` (Mesa main still gates
v7/Bifrost behind it: "not well-tested") and preloads the NPU guard (panvk's device discovery also
opens the etnaviv render node). It refuses to run without the guard.

## What was built

- Source: worktree `~/Documents/AI_Projects/mesa-panvk`, branch `panvk-main` = upstream Mesa main
  8a9009e0482c (2026-11-14, 27.0.0-devel), no local patches. Same upstream base as mesa-llm and
  mesa-upstream-fixes.
- Config (log `../mesa-panvk-configure.log`): `-Dvulkan-drivers=panfrost -Dgallium-drivers= -Dpanfrost-rust=false
  -Dplatforms=x11,wayland`, release, LLVM 20 for mesa_clc/precomp. No GL/EGL/GBM.
- `-Dpanfrost-rust=false`: main needs Rust >= 1.85 for "kraid", the new Rust compiler, but kraid is only
  used for arch >= 9 (Valhall); the G52 (v7) always uses the C Bifrost compiler. System rustc is 1.75.
- Installed to `mesa-panvk/install` (ICD `install/share/vulkan/icd.d/panfrost_icd.aarch64.json`).
- Rebuild: `ninja -C ~/Documents/AI_Projects/mesa-panvk/build install`.

Vulkan 1.3 for Bifrost (v6/v7) is in Mesa main only; every release up to 26.2.6 returns 1.0 for
PAN_ARCH < 10 (`get_api_version()` in `src/panfrost/vulkan/panvk_vX_physical_device.c`).

## Verified 2026-11-24 (`./check.sh`, GPU only, NPU guarded)

| Check | Result |
|---|---|
| vulkaninfo | apiVersion 1.3.368, Mesa 27.0.0-devel (git-8a9009e048), conformance 0.0.0.0 |
| `test/vk13_test`: all features 1.3 requires | reported |
| dynamic rendering + synchronization2 + vkQueueSubmit2 draw, every pixel checked | PASS |
| buffer-device-address compute (100k values) + timeline semaphore | PASS |
| timeline wait-before-signal (GPU waits on a host signal) | PASS |
| maintenance4, private data | PASS |
| vk_bench2 (one training step, gradients vs CPU) | match; 179.8 ms/step vs 182.1 on 25.2.8 (not AWAKE) |
| vkcube-wayland / vkcube (X11), 300 frames | exit 0, ~60 fps (vsync) |
| new kernel GPU error lines, all runs | 0 |

Finding: system panvk 25.2.8 already exposes every 1.3 feature as an extension and the same GPU tests
pass on it; it only reports apiVersion 1.0. So the gain is that programs requiring core 1.3
(DXVK 2.x, vkd3d-proton, 1.3-only apps) now accept the device.

Not conformant (conformanceVersion 0.0.0.0): the docs table lists Vulkan 1.3 for G52 but the only
Vulkan conformance footnote is Mali-G610 1.4.

## Not covered

- 32-bit (armhf) and x86 (FEX/Steam) builds of panvk; `x86-mesa-panfrost` builds GL only.
- Making it the system default: would need the gate variable set globally and every Vulkan program
  would probe the NPU node without the guard.

## fp16 (2026-11-26)

See `FP16.md`: the G52's fp16 hardware works through panvk if the shader just uses it (Mesa only warns about the
unreported capability). `test/fp16/fp16_test` checks 20 ops against Vulkan's precision rules and measures FMA (1.89x)
and fp16-storage read speed (1.56x). `PANVK13_ICD=FILE ./panvk13 ...` runs against another build, e.g. the fp16 test
build in `~/Documents/AI_Projects/mesa-panvk-fp16`.
