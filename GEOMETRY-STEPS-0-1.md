# Geometry shaders, steps 0 and 1: what to change (Jordan writes the driver code)

Companion to `GEOMETRY-SHADER-PLAN.md`. Steps 2-6 and the overall status: `GEOMETRY-STEPS-2-8.md`. Written 2026-12-07 against `bcecec8462a1`/`820656265138`; line numbers are from
`mesa-panvk-fp16` as checked out that day. `shader.c` = `src/panfrost/vulkan/panvk_vX_shader.c`, `draw.c` =
`src/panfrost/vulkan/jm/panvk_vX_cmd_draw.c`.

    cd ~/Documents/AI_Projects/mesa-panvk-fp16
    git worktree add -b g52-geometry ../mesa-panvk-gs bcecec8462a1

Build the untouched branch first and run the baseline (section "Checks") before editing.

## Step 0: draws land in every layer

Confirmed 2026-12-07 on the installed driver: `nullrp_test` at 4 and 16 layers counts 4x and 16x the samples.

**0a. Replay only when the VS writes gl_Layer** (`draw.c:1471` and `draw.c:1546`, the two `enabled_layer_count`)
- With a view mask: unchanged. Without one: `layer_count` if the VS writes the layer, otherwise 1.
- No new flag is needed. `lower_layer_writes()` is the only thing that makes a non-multiview VS read the `layer_id`
  sysval, so `shader_uses_sysval(vs, graphics, layer_id)` answers the question. `fau` is already serialized, so cached
  pipelines work too. (The dxvk-probe README said a new flag was needed; it is not.)
- Put it in one helper used by both functions. vk_meta's own layered VS writes gl_Layer, so layered clears still replay.

**0b. Attachment-less passes: do not run a fragment job for every layer** (`jm/panvk_vX_cmd_buffer.c:165`)
- Add a bool to `panvk_batch.fb` (`jm/panvk_cmd_buffer.h:34`); set it in both draw functions when a draw replays layers.
- In `cmd_close_batch`: with no view mask, `render.bound_attachments == 0` and that bool false, use 1 layer.
- With attachments keep all layers: they still need their load, clear and store.

Make 0a and 0b separate commits. 0a fixes wrong results; 0b fixes the timeout.

## Step 1: run the VS as a compute job

### 1.1 Build files
- `meson.build:1048`: add `with_panfrost_vk` to `with_poly`.
- `src/panfrost/vulkan/meson.build:168`: `link_with : [libpoly_nir]` on the per-arch static library. Not `idep_libpoly`:
  it compiles `libpoly.cpp` into each of the 7 per-arch libraries, which are linked whole -> "multiple definition" (2026-12-09).

### 1.2 `panvk_shader.h`
- `panvk_vs_variant`: add `PANVK_VS_VARIANT_SW` after `HW`, and its entry in `panvk_vs_shader_variant_name[]`.
- No new output-mask field (changed 2026-12-09): reuse `variant->info.outputs_written` (`pan_compiler.h:530`). The compiler
  fills it for every stage, nothing reads it for compute shaders, and the whole `info` is already serialized. See 1.3.
- `panvk_graphics_sysvals`: add two `aligned_u64`: the address of `poly_vertex_params`, and the address of the attribute
  rate table (1.4). Keep `blend` first and `common` where it is (static asserts check this). Suggested place: inside the
  `#if PAN_ARCH < 9` block after `layer_id` (other GPU generations unchanged; code using them then needs the same `#if`).

### 1.3 `shader.c`, vertex case of `panvk_compile_shader` (1433)
- **Move `panvk_lower_nir()` out of the variant loop**, onto `info->nir` before it. Inside the loop, two variants would
  fill `shader->desc_info` twice and leak its map.
- Compile SW only when the next stage may be a geometry shader, or when the debug flag (1.6) is set.
- `varying_layout` stays HW-only (it already is).
- For SW, skip `pan_nir_lower_mediump_io` in `panvk_lower_nir_io()`: a 16-bit output would not match what a GS reads.

Then a new function lowers the SW variant. The order matters:

1. `nir_lower_io_to_scalar` on outputs, then `nir_shader_gather_info`. Save `inputs_read` and `outputs_written`.
2. **Undo the Bifrost vertex ID lowering.** `bifrost_preprocess_nir` already turned `load_vertex_id` into
   `load_raw_vertex_id + load_raw_vertex_offset`, so `poly_nir_lower_sw_vs` would find nothing. Replace
   `load_raw_vertex_id` with `load_vertex_id`, and `load_raw_vertex_offset` with 0. (The upstream draft has no such step.)
3. Lower `load_input` to `load_attr_pan` yourself (1.4), then `nir_opt_cse`.
4. `poly_nir_lower_sw_vs`, `poly_nir_lower_vs_before_gs`, `poly_nir_lower_sysvals`.
5. Set the stage to COMPUTE, workgroup size 1x1x1, clear `info.cs` and `xfb_info`.
6. Replace the `load_vertex_id_zero_base` and `load_instance_id` that step 4 added with `global_invocation_id` x and y.

After `panvk_compile_nir()` for SW, fix two values by hand, because that function sees a compute shader:
- `variant->info.attribute_count`: the last used generic attribute + 1, or `MAX_VS_ATTRIBS + image count` with images. The
  RSD uses it, so do this before the upload loop at the end.
- `variant->info.outputs_written`: the mask saved in step 1 (after lowering it no longer matches the shader's outputs).

In `panvk_lower_sysvals` (about 80-220): add `load_vertex_param_buffer_poly`, and relax the VERTEX assert in
`load_draw_id`. `ro_sink_address_poly` is already there.

### 1.4 Vertex fetch (the part being tested)
Do not use `pan_nir_lower_vs_inputs`: it uses the raw vertex ID and the hardware instance rules. Write a variant that
always passes instance 0 to `load_attr_pan` and computes the element itself:

| Input rate | Element |
|---|---|
| per vertex | `load_vertex_id` (poly turns it into index + first vertex) |
| per instance, divisor > 0 | `load_instance_id / divisor` |
| per instance, divisor 0 | 0 |

The base instance stays in the attribute descriptor's offset, as today. Read rate and divisor from a small table at draw
time (one instance-rate mask and 16 divisors), because the vertex input state can be dynamic. `nir_lower_idiv` runs
later in postprocess, so a plain `nir_udiv` is fine.
- (2026-12-12) `bifrost_compile.c:1500` asserts `load_attr_pan` only in VERTEX: relax it to COMPUTE too (own commit). v7
  compute jobs already have attribute tables (images use `lea_attr_pan` there).
- (2026-12-12) Template: copy `lower_vs_input_intr` from `compiler/pan_nir_lower_vs_inputs.c`; keep the dest type,
  handle and component handling; change only the two index sources (element per the table, instance 0). Run it at the
  TODO in `panvk_nir_lower_vs_to_cs`, before `poly_nir_lower_sw_vs` (poly rewrites the `load_vertex_id` and
  `load_instance_id` it emits). Needs `#if PAN_ARCH < 9` (the table address sysval only exists there).
- (2026-12-12) DONE by Jordan, uncommitted: assert relaxed; `struct panvk_sw_vs_attrib_rates` in `panvk_shader.h`
  (inside the `#if PAN_ARCH < 9` block after `panvk_desc_table_id`); `lower_sw_vs_input_intr` in `shader.c` before
  `panvk_nir_lower_vs_to_cs`. 1.5 must fill this struct per attribute (bit i of `per_instance`, `divisor[i]`) and put its
  address in `attribute_rate_table_addr`.

### 1.5 `draw.c`: descriptors and the job
- New struct in `panvk_draw_data` with the CPU-side draw: vertex count, instance count, first vertex (or vertexOffset),
  base instance, index address, index size, index range. Fill it in `CmdDraw` and `CmdDrawIndexed`; the latter only passes
  an indirect buffer on today.
- Attribute tables: allocate separate ones for SW. `panvk_draw_emit_attrib_buf` must always use
  `MALI_ATTRIBUTE_TYPE_1D` with the real stride, also for per-instance data and for one instance (today's single-instance
  path sets stride 0). `panvk_draw_emit_attrib` must add *this struct's* base instance to the offset.
- Upload `poly_vertex_params`: `poly_vertex_params_init` with the saved mask and {1,1,1}, then
  `poly_vertex_params_set_draw`, then index fields and `output_buffer`. Index address = buffer + firstIndex * size; range
  = `poly_index_buffer_range_el()`. If firstIndex is past the end, use `PAN_SHADER_OOB_ADDRESS`.
- Sysvals: set the two addresses, `vs.first_vertex` and `vs.base_instance` in `state.gfx.sysvals`, call
  `cmd_prepare_gfx_push_uniforms` with the SW variant, then restore the two `vs` values. For indexed draws the HW path
  leaves them 0 for the GPU helper to patch.
- COMPUTE_JOB: model it on `cmd_dispatch` in `jm/panvk_vX_cmd_dispatch.c`. Workgroups = (vertices, instances, 1), size 1x1x1.
  In the DRAW section: the SW variant's `rsd`, the new attribute tables, UBO/texture/sampler tables from
  `state.gfx.vs.desc`, the SW push uniforms, and `batch->tls.gpu`. Leave `offset_start` and `instance_size` at their defaults.
- Raise `batch->tlsinfo.tls.size` to cover the SW variant.
- Add the job after `prepare_draw()`, depending on `copy_desc_job_id`.
- (2026-12-12) Locations on c8eb22e8ced3+2 (`draw.c` = `jm/panvk_vX_cmd_draw.c`, JM is v6/v7 only so no `#if`):
  `panvk_shader_sw_variant()` after `panvk_shader_hw_variant` (`panvk_shader.h:516`, check `code_mem`: `rsd` is pre-v9 only);
  `sw` struct at the end of `panvk_draw_data` (`draw.c:82`), filled in `CmdDraw` (1777) and `CmdDrawIndexed` (1823; indexed
  draws go through `panvk_cmd_draw_indirect`); SW attribute + rate tables after `panvk_draw_prepare_attributes` (705), use
  `vi_binding_strides` for stride and base-instance offset; job function before `prepare_draw` (1185); job-count check
  1204 +1; needs `#include "poly/geometry.h"`. CPU index address: `poly_index_buffer()` is GPU-only, use
  `PAN_SHADER_OOB_ADDRESS` (panvk's ro sink, `shader.c:214`). Call sites (1.6): `draw.c:1464` and after 1538.
  Run hook tests with `MESA_SHADER_CACHE_DISABLE=true` (a cached HW-only shader has no SW variant).

### 1.6 Test hook (throwaway commit, never upstream)
- New `PANVK_DEBUG` option `sw_vs` (`panvk_instance.c:37` and the flag enum).
- When set: compile the SW variant for every VS, and launch it before each direct draw, with `output_buffer` = the first
  8 bytes of `cmdbuf->state.push_constants.data`. **Only use the flag with `swvs_test`**: any other program would make the
  GPU write to whatever its push constants contain.
- Skip the launch when the VS uses images. Those tables are a step 2 problem.

## Baseline result (2026-12-07, untouched bcecec8462a1, asserts on)

`vk-cts/results/gs-base-bcecec8462/`: 5935 tests, 4061 Pass, 1730 NotSupported, 144 Crash, 0 Fail, no GPU faults in the kernel log.
- All 144 crashes are one assert: `panvk_vX_query_pool.c:75`, "Unsupported query type". `dEQP-VK.multiview.*queries*` creates a
  TIMESTAMP query pool even when the test does not use it, and v7 has no case for that type. List: `lists/gs-baseline-assert144.txt`.
- With asserts off (installed driver 0a219dbe19) those 144 give 105 Pass, 21 Fail, 18 DeviceLost, depending on the view mask.
  Cause not investigated (the missing case is undefined behaviour there). Already broken before step 0.
- So multiview + occlusion queries are not covered by this baseline. Step 0a must leave the view-mask path unchanged.
- The untouched build is frozen in `mesa-panvk-gs/install-base`; new builds go to `mesa-panvk-gs/install`:
  `nice ninja -C build -j2 install`, then `PANVK13_ICD=$HOME/Documents/AI_Projects/mesa-panvk-gs/install/share/vulkan/icd.d/panfrost_icd.aarch64.json`

## Step 0a result (2026-12-08, Jordan's uncommitted diffs: vk-cts/results/gs-step0a.diff, then gs-step0a-helper.diff)

- CTS gs-baseline list: 5935 tests, 0 results changed from the baseline, no GPU faults (`vk-cts/results/gs-step0a.log`).
- v7 has `shaderOutputLayer = false`, so only vk_meta's layered clears write gl_Layer; 339 layered clear tests pass.
- `nullrp_test` gained an indirect mode (last argument 2) and now frees its objects (it aborted at exit with asserts on).
- Rerun everything for a new diff: `vk-cts/gs-check.sh TAG` (builds, freezes `install-TAG`, layer test, CTS, comparison).

## Step 0b result (2026-12-08, on top of 0a commit 4ecf35b77a6c; tested diff: vk-cts/results/gs-step0b.diff)

- CTS gs-baseline list: 0 of 5935 results changed from the baseline (`vk-cts/results/gs-step0b.log`).
- 16384x16384 attachment-less pass: 8 layers 134-166 ms (0a) -> 48-49 ms (0b); 256 layers 46-54 ms, direct and indirect,
  correct samples (the original driver hit the kernel job timeout). Not yet tried in Portal 2.
- `BIG=<control tag> vk-cts/gs-check.sh TAG` includes the huge passes.

## Checks

    # baseline, on the untouched build, then again after each step
    cd ~/Documents/AI_Projects/vk-cts
    PANVK13_ICD=<new build's icd json> ../panvk13/panvk13 nice -n 5 python3 run_cts.py \
        --caselist lists/gs-baseline.txt --out results/gs-base-bcecec8462 -j 2

    # step 0 (4 and 16 layers must report 262656 samples; try the 256-layer case only after 0b)
    cd ~/Documents/AI_Projects/dxvk-probe
    PANVK13_ICD=... ../panvk13/panvk13 ./out/aarch64/nullrp_test out/shaders 1368 768 16

    # step 1
    cd ~/Documents/AI_Projects/panvk13/test/swvs
    PANVK13_ICD=... PANVK_DEBUG=sw_vs,sync ../../panvk13 ./swvs_test

`swvs_test`: 36 cases (no/u16/u32 index, divisors 1/3/0, 1 and 5 instances, zero and non-zero bases). Exit 0 = pass, 1 = wrong
data, 3 = nothing written. Its expected values were checked on lavapipe with `--self`: 36/36. On today's G52 driver it
exits 3, as it should.

Reading failures:

| Symptom | Look at |
|---|---|
| nothing written | hook, SW variant not compiled, job not in the chain |
| every ID right, attributes wrong or zero | LD_ATTR in a compute job, or `attribute_count` in the RSD |
| IDs wrong everywhere | 1.3 step 2 or step 6 |
| only 5-instance cases fail | instance source not 0, or attribute buffer type not 1D |
| only indexed cases fail | `index_*` fields in `poly_vertex_params` |
| only "base yes" fails | `first_vertex` sysval, base instance in the attribute offset |
| data right but shifted between outputs | output mask differs between the shader and `poly_vertex_params` |
