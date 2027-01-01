# Plan: geometry shaders on the Mali-G52 by wiring src/poly into panvk

Written 2026-12-07 from reading the source. Nothing has been built or run yet. Paths are relative to
`~/Documents/AI_Projects/mesa-panvk-fp16` (upstream base 8a9009e0482c, 2026-11-06). Line numbers are from that tree.

Goal: `geometryShader = true` on v7, behind an opt-in switch, running on the GPU, passing `dEQP-VK.geometry.*`.
Not in this plan: transform feedback, tessellation, multiview + GS, pipeline statistics.

## 1. Read first: upstream has a draft

Mesa MR 38401, "Draft: Very Draft! Panvk Geometry Shaders" (Faith Ekstrand, with commits by Mary Guillemard and Olivia
Lee), opened 2025-11-12. The newest commit is from 2025-11-26 and the MR was last updated 2026-08-10. Its own
description calls the GS parts "pretty sketchy".
https://gitlab.freedesktop.org/mesa/mesa/-/merge_requests/38401

| Part | In the draft | In our tree |
|---|---|---|
| Refactors (`desc_info` per shader, `draw_info` with prim/index, VS variant enum, poly heap) | yes | largely merged |
| Compile the VS as compute, and the GS into 4 variants | yes, shared by all GPUs | no |
| GS binding, sysvals for the poly parameter buffers | yes | no |
| Launch a GS draw (`launch_gs`) | **CSF only (v10+)** | no |
| Launch a GS draw on the job manager (JM), which is what the G52 uses | **no** | no |
| Restart/adjacency kernels | `#if PAN_ARCH >= 10`, 16-wide | no |

The draft sets `geometryShader = true` for every GPU, but on JM nothing would launch the GS. So the compile side can
follow the draft, and **the JM draw path is the new work**.

Second reference: KosmicKrisp, already in our tree, is a small complete poly user without transform feedback.
See `src/kosmickrisp/vulkan/kk_shader.c:1077-1180` and `kk_launch_gs_prerast` at `kk_cmd_draw.c:2208`.

## 2. Who does what

Panfrost's AI policy (`docs/drivers/panfrost.rst`) covers both `src/panfrost` and `src/poly`: AI may analyze code, read
test logs and sanity-check patches, but people write the patches and the project communication.

- Jordan: all code in `src/panfrost` and `src/poly`, and any message to upstream.
- Claude: test programs outside Mesa, CTS runs, reading dumps and logs, reviewing diffs.

Use a new worktree and branch from `bcecec8462a1` (the driver Steam uses, with Jordan's fixes). Do not start from
`g52-robustness2`: its top two commits are `Generated-by: LLM`.

## 3. How a GS draw works with poly

    VS as compute  ->  [GS main as compute]  ->  GS "rast" as a hardware vertex shader  ->  tiler  ->  FS
    writes outputs     writes an index buffer     re-runs the GS, keeps one output vertex
    to memory          (dynamic shape only)

`poly_nir_lower_gs()` returns `main`, `rast`, `count` and `pre_gs`. `count` and `pre_gs` serve transform feedback and
statistics; KosmicKrisp throws both away, and so can we.

It also picks a shape, and the shape decides how hard the draw is:

| Shape | When | Rasterization draw | `main` needed? |
|---|---|---|---|
| STATIC_PER_INSTANCE | fixed count, list-like output | non-indexed | no |
| STATIC_PER_PRIM | fixed count, one strip | non-indexed, one instance per input primitive | no |
| STATIC_INDEXED | fixed count, several strips | small 8-bit index buffer | no |
| DYNAMIC_INDEXED | output count depends on data | 32-bit index buffer written by `main` | yes |

"Not needed" holds because panvk does not expose `vertexPipelineStoresAndAtomics` on v7, so the GS has no side effects.
(The `force_enable_shader_atomics` driconf option breaks that assumption; always dispatch `main` when it is set.)

**So the first milestone is one extra compute job plus a normal direct draw.**

## 4. Problems specific to the G52

1. **Vertex fetch from a compute job.** On v7, attributes come from descriptors sized for the hardware draw
   (`jm/panvk_vX_cmd_draw.c:479`): instanced draws use modulus/divisor types based on `padded_vertex_count`. The compute
   VS pulls arbitrary indices, which can exceed that count.
   Proposal: for this path emit only plain 1D attribute buffers, and let the shader compute the element:
   the vertex ID for per-vertex data, `instance / divisor` for per-instance data. `load_attr_pan` already takes explicit
   vertex and instance sources (`pan_nir_lower_vs_inputs.c`). Divisor 0 and base instance need care.
   *Unproven: that LD_ATTR behaves this way in a COMPUTE job on v7. Step 1 tests it.*
2. **Image table offset.** Images share the attribute table. They start at `MAX_VS_ATTRIBS` in a VS and at 0 in other
   stages (`panvk_vX_shader.c:1137`). The compute VS has attributes but is no longer stage VERTEX; GS `rast` is stage
   VERTEX but has no attributes, and shares `desc_info` with `main`. Choose the offset per API stage, not per NIR stage.
   Both of Jordan's earlier VS image fixes were in this area.
3. **Layers.** v7 has no hardware layer output. panvk replays the draw once per layer and culls in the VS
   (`lower_layer_writes`, `panvk_vX_shader.c:226`). Two consequences:
   - The pass looks for output *variables*, but poly's `rast` has lowered I/O (`store_output`). It needs an
     intrinsic-based version, or it must run on the GS before poly, at each EmitVertex.
   - A shader that does not write `gl_Layer` currently draws into *every* layer (the "third panvk bug" in
     `dxvk-probe/README.md`). Fix this first: 100 of the 200 geometry tests are `layered`.

   The compute VS must run once per draw, not once per layer.
4. **Memory for dynamic shapes.** Output vertex IDs are sparse: `pot(max_vertices) * pot(prims) * instances`. JM sizes
   varying buffers by index range. Example: `max_vertices = 64`, 10,000 triangles -> 1,048,576 slots; position plus 3 vec4
   varyings = 64 MiB for one draw, again for each layer. The poly heap is 128 MiB (`panvk_device.h:31`), and overflow
   aborts the kernel. Split large draws into primitive batches, or compact the IDs.
5. **Point size turns off IDVS on v7** (`bifrost_nir.c`, `bi_should_idvs`). A dynamic draw would then shade the whole
   sparse range. Keep `shaderTessellationAndGeometryPointSize = false` at first.
6. **Subgroups are 8 wide.** `poly_prefix_sum` hardcodes 32 (`sub_group_broadcast(sg, 31)` in `src/poly/geometry.h`), so it
   is wrong here. Only transform feedback and tessellation need it. `cl/restart.h` reads the subgroup size at run time, so
   restart should work with a v7 kernel, probably `KERNEL(64)` or `KERNEL(8)`.
7. **The 500 ms job timeout.** `rast` re-runs the GS for every output vertex, so cost grows roughly with the square of the
   output count. A heavy GS can hit the timeout, and a GPU reset also hits the desktop.

## 5. Steps

Each step ends with a check. Do not start the next one until it passes.
**Progress and edit points for steps 2-6: `GEOMETRY-STEPS-2-8.md` (the tracker, 2026-12-08).**

**0. Baseline and layer fix** (exact edits for steps 0 and 1: `GEOMETRY-STEPS-0-1.md`)
- Read MR 38401 and check its state again. Jordan may want to ask on `#panfrost` whether JM support is wanted or under way.
- Run CTS on the unmodified branch for `dEQP-VK.draw.*`, `dEQP-VK.pipeline.*vertex_input*` and
  `dEQP-VK.renderpass*` subsets, and keep the results as the regression baseline.
- Fix the missing-`gl_Layer` bug. Check: `nullrp_test` gives 262656 samples at 4 and 16 layers.

**1. Prove vertex fetch from compute (small, decides the approach)**
- Build glue: add `with_panfrost_vk` to `with_poly` (`meson.build:1048`) and link `libpoly_nir` / `idep_libpoly` into panvk.
- Compile `PANVK_VS_VARIANT_SW`: `pan_nir_lower_vs_inputs` early, then `poly_nir_lower_sw_vs`,
  `poly_nir_lower_vs_before_gs`, `poly_nir_lower_sysvals`, then stage = COMPUTE with workgroup 1x1x1.
  Scalarize outputs first (KosmicKrisp notes that poly breaks on vectorized outputs below 32 bits).
- Add `poly.vertex_params` and `poly.geometry_params` to `panvk_graphics_sysvals`.
- Dispatch it as a COMPUTE job with the attribute tables bound.
- Check: the output buffer matches the expected values for float, unorm8 and 16-bit formats; indexed and non-indexed;
  instance divisors 0, 1 and 3; non-zero base vertex and base instance.
- **If LD_ATTR fails here:** fetch with `load_global` plus format conversion in NIR, as KosmicKrisp does
  (`kk_lower_vs_vbo`). That costs more code, and dynamic vertex input gets harder.

**2. First triangle: static non-indexed shapes, direct draws, one layer**
- Compile the GS variants (the draft's `MESA_SHADER_GEOMETRY` case). Serialize `poly_gs_info` with the shader, or cached
  pipelines will break.
- Bind the GS; give it descriptor state, a descriptor-copy job and push uniforms.
- Add a "last vertex stage" helper and review all 21 places that mention `panvk_shader_hw_variant`. With a GS, linking,
  varyings, IDVS, TLS size and the RSD must use GS `rast`, not the VS.
- JM chain: descriptor copies -> VS compute -> IDVS or vertex+tiler job, with explicit job dependencies. Also raise the
  per-draw job estimate in `prepare_draw()` (now `4 * layer_count`).
- The rasterized topology comes from `gs_info.mode`, not from the pipeline's input topology.
- Check: own test draws point -> quad, pass-through triangles and a wireframe GS, compared with lavapipe pixel by pixel.

**3. Indexed input and the two indexed shapes**
- Indexed direct draws: fill `poly_vertex_params.index_buffer`. The shader pulls indices, so no min/max search is needed.
- STATIC_INDEXED: upload `topology[]`. The index range is known at compile time.
- DYNAMIC_INDEXED: dispatch `main`, draw with restart on, and apply the limit from problem 4.
- Check: `dEQP-VK.geometry.{basic,emit,input,instanced,varying}.*` (94 tests), except those needing step 4 or 5.

**4. Layers, primitive ID, adjacency, restart**
- `gl_Layer` through `rast` (problem 3), with the VS compute job only once.
- `gl_PrimitiveID` in the FS, both with a GS and without one: the feature enables both.
- Adjacency topologies, including draws *without* a GS, which must ignore the extra vertices.
- Primitive restart on GS input: unroll it first with `poly_unroll_geometry` in a new v7 kernel.
- Check: `dEQP-VK.geometry.{layered,builtin_variable}.*` (106 tests).

**5. Indirect draws**
- A v7 `gs_setup_indirect` kernel fills the parameters and allocates from the poly heap. JM has no indirect dispatch, so
  the kernel must also patch the job descriptors, as `panlib_indirect_dispatch` does, and handle zero-size draws.
- Check: the indirect GS tests in `dEQP-VK.draw.*`, plus secondary command buffers (heap reset).

**6. Expose it, opt-in**
- Switch: an environment variable such as `PANVK_G52_GEOMETRY=true`, off by default, like the robustness2 one.
- Limits: start at the Vulkan minimums: 32 invocations, 64 input and 64 output components, 256 vertices, 1024 total
  components. The draft advertises 128/128/1024 vertices, which makes problems 4 and 7 worse.
- Check: all 200 geometry tests, then the step 0 baseline with no regressions, then `vk13_test`.
- Then the i386 build. Check `sizeof`/`offsetof` of every struct shared between CPU and GPU on both ABIs: the two earlier
  i386 bugs were exactly that. The poly parameter structs are `PACKED`, which helps.

## 6. Testing rules

- Always run through `panvk13/panvk13` (NPU guard) with `PANVK13_ICD` pointing at the new build. Never install it
  system-wide before step 6 passes.
- Use `PANVK_DEBUG=sync` while developing, and watch `journalctl -k` for GPU faults and `sched timeout`.
- Build with `-j2`. CTS runner: `vk-cts/run_cts.py`.
- Include one normal VS+FS program in every check: most regressions will come from the `hw_variant` changes.

## 7. Is it worth it?

- **Portal 2 and other D3D9 games: little gain.** D3D9 has no geometry shaders. DXVK 2.0 wants the feature flag, and uses
  a GS only for its own blit/copy/resolve passes when `shaderOutputLayer` is missing. The probe layer already replaces
  those. Geometry shaders would not fix the in-game hang; the layer fix in step 0 targets its cause.
- **Where it counts:** D3D10/11 games and Vulkan or Zink programs that really use a GS. D3D11 through DXVK needs other
  missing features as well.
- **Performance:** expect it to be slow. It is a compatibility feature.

Recommendation: do steps 0 and 1. Step 0 fixes a real bug by itself, and step 1 settles the biggest unknown cheaply.
Decide about the rest after that. Steps 2 and 3 are the bulk of the work; step 4 has the most corner cases.
