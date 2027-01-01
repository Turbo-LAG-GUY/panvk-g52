# Geometry shaders, steps 2 to 6: tracker and edit points

(Step 7, tessellation, was added 2026-12-13, step 8, BC4/BC5 textures, on 2026-12-29, and step 9, BC6H/BC7 textures, on
2027-01-01. All are in this file too.)

Started 2026-12-08. Jordan decided that day to do the remaining steps. This file tracks them and lists what each one touches.
**New session? Start with `GEOMETRY-HANDOFF.md`** (state, workflow, commands, step 1 gotchas, refreshed line numbers).
- Why and how it works: `GEOMETRY-SHADER-PLAN.md` ("problem N" below means its section 4).
- Steps 0 and 1 in detail: `GEOMETRY-STEPS-0-1.md`.
- Line numbers: branch `g52-geometry` at `7db7eb171733` (`~/Documents/AI_Projects/mesa-panvk-gs`). They move as code is added.
- `shader.c` = `src/panfrost/vulkan/panvk_vX_shader.c`, `draw.c` = `src/panfrost/vulkan/jm/panvk_vX_cmd_draw.c`.

**Who does what** (Panfrost AI policy): Jordan writes everything in `src/panfrost` and `src/poly`, the commit messages and
anything sent upstream. Claude writes tests outside Mesa, runs builds and CTS, reads dumps and reviews diffs.

## Status

| Step | What | State | Done when |
|---|---|---|---|
| 0a | Draw once when the VS does not write `gl_Layer` | **done** `4ecf35b77a6c` | 0 of 5935 results changed |
| 0b | No fragment jobs for unused layers | **done** `7db7eb171733` | 0 of 5935 changed; 256-layer pass 46-54 ms |
| 0 | Same driver, 32-bit, in Portal 2 | **done** 2026-12-08, see Log | `sp_a1_intro2` runs with `ALTA_PROBE_NULLPASS=0` and no `sched timeout` |
| 1 | Run the VS as a compute job | **done** 2026-12-12, `22c2e04485e8` (+ hook, now `578ecad526c6`) | `swvs_test` 36/36 |
| 2 | First triangle: static shapes, direct draws, one layer | **done** 2026-12-13: 2a `443ff2e134b4`, `97d0089514d6`, `56eeae7cbb13`; 2b + 2c `e6e9ef52406d`; 2d `11352f12cd0e`. Point-input GS match lavapipe; triangle-input GS are always dynamic in poly (see the 2d finding), so their cases and the GS dynamic SSBOs moved to step 3 | `test/gs` point-input cases match lavapipe |
| 3 | Indexed input, indexed and dynamic shapes | **done** 2026-12-13: `c6e4aceb2892` (IDVS deps), `64a2b1b1561b` (poly), `e3df6ec83b01` (GS dyn SSBOs), `95737430e0af` (PrimitiveID), `68ba6f37e93c` (JM launch); limits in the hook. `test/gs` 12/12, CTS 84 Pass + 10 NotSupported, 0 failures | `basic emit input instanced varying` (94 tests) |
| 4 | Layers, primitive ID, adjacency, restart | **done** 2026-12-14: `c74413e32c79` (cube preload), `57fc60695f91` (layer cull), `ce3240e8ee51` (pan PrimitiveID layout), `d4d65fd49c2b` (FS PrimitiveID), `c19174c21a20` (adjacency), `d0cb5fea6d3c` (poly), `895082484242` (restart); hook now `f92cdd206996`. Geometry list 104 Pass + 2 NotSupported, adjacency/PrimitiveID extra list 406 Pass + 76 NotSupported, 0 faults | `layered builtin_variable` (106 tests) |
| 5 | Indirect draws | **done** 2026-12-14: `d7ce2a09aa65` (upstream JM fix: empty indexed indirect draws), `242949d8a8fc` (5a), `b8118794e38f` (factor GS jobs), `0a3b5d782e3a` (indirect GS); hook now `893cf8b7a706`. `test/gs` 27/27 direct + `--indirect`, step 3/4 lists unchanged, 0 faults | `test/gs --indirect` + new cases (CTS has almost no GS + indirect tests) |
| 6 | Opt-in switch, limits, 32-bit build | 5 of 8 boxes ticked 2026-12-14 (`install-step6a`), committed 2026-12-15 as `09e91502d521` (hook dropped); 32-bit + FEX done 2026-12-15; Steam copies installed 2026-12-15, system = root step 310 (Jordan); open: DXVK/Portal 2, upstream decision | all 200 geometry tests, no baseline regressions |
| 7 | Tessellation through `src/poly`, plus `multiDrawIndirect` on JM | 7a done 2026-12-14, committed 2026-12-15 as `632681fa1757`. **7b-7f done 2026-12-15**: 7b-7e committed 03:27 as `158391293ccc` "panvk: Add opt-in v7 tessellation support" (agent-written WIP + fixes for the 3 `test/tess` bugs; trailers `Assisted-by: LLM` + `Co-authored-by: Copilot`); 7f run on that commit. Nothing pushed | `dEQP-VK.tessellation.*` sample passes; DXVK reports feature level 11_0 |
| 8 | BC4/BC5 textures, emulated (the G52 has no BC4-BC7 in hardware) | **code written (uncommitted), verified 2026-12-31**: 0 of 5935 changed (switch off, on, all three on), `test/bc45` 24/24, BC CTS 3544 Pass / 1 Fail (host image transfer, see 8.2); open: 8.2 fix, file header, 8.11 | `texture.compressed` BC4/BC5 cases pass, 5935 baseline unchanged, Astroneer shows its normal maps |
| 9 | BC6H/BC7 textures, emulated; then `textureCompressionBC` = true with the switch on | **added 2027-01-01, not started**; after step 8 is committed | `test/bc67` passes, BC6H/BC7 CTS cases pass, every BC case gated on `textureCompressionBC` runs and passes, 5935 baseline unchanged, Astroneer with 0 BC stand-ins |

Rules: one step at a time, each ends with its check plus `vk-cts/gs-check.sh TAG` (the 5935-test regression list). Step 1
decides how vertex fetch works, so the step 2 details below may change after it.

## Step 2: first triangle

Goal: non-indexed direct draws, GS shapes `STATIC_PER_INSTANCE` and `STATIC_PER_PRIM`, no layers, no images in VS or GS.

**2a. Compile the GS** (`panvk_shader.h`, `shader.c`)

Refreshed 2026-12-12 on HEAD `0213ca4a5c59` (the bullets below keep the old `7db7eb171733` numbers):
A `panvk_shader.h:450` enum `{RAST, MAIN}` (2 variants: v7 exposes no XFB or pipeline statistics, so `count` and `pre_gs`
are freed as in KK; the draft keeps 4). RAST must be index 0: a variant never compiled is zeroed, and a zero
`info.stage` is VERTEX, so `compile_shaders` (`shader.c:1855`) would otherwise pick it up.
B `panvk_shader.h:460` `struct poly_gs_info gs_info` (plain data, 64-byte topology) + `#include "poly/nir/poly_nir.h"`.
C `panvk_shader.h:468` and `482`: count and names (`panvk_shader_variant_name` asserts 1 variant for non-VS stages).
D `panvk_shader.h:181` sysval `poly_geometry_params_addr` (needed already to compile: `main` and `rast` load it). Batch A-D:
one header edit = one ~10 min rebuild.
E `shader.c:106` lower `load_geometry_param_buffer_poly` to it; `nir_divergence_analysis.c:404` uniform list (as `bcea778c63a2`).
F GEOMETRY case before FRAGMENT (`shader.c:1653`; must also come before `default:`, which uses `panvk_shader_only_variant`).
`panvk_lower_nir_io(nir, false)`: `pan_nir_lower_mediump_io` asserts on GEOMETRY (`pan_compiler.c:492`).
`rast` is `nir_shader_clone(NULL, gs)` (`poly_nir_lower_gs.c:688`): free it after compiling; `main` = `info->nir`, freed
by `compile_shaders`. Main only reads `load_global_invocation_id` (`poly_nir_lower_gs.c:284`, 290), no compute sysvals.
G problem 2: after compiling `rast`, set `attribute_count` = image count (images were lowered for GEOMETRY, offset 0,
`panvk_vX_nir_lower_descriptors.c:202`; `shader.c:1128` adds `MAX_VS_ATTRIBS` because NIR says VERTEX).
H `noperspective` (`shader.c:998`): no change; `rast` gets it (right), `main` and the SW VS are COMPUTE by then.
I serialize `gs_info` after `shader_desc_info_serialize` (`shader.c:2220`) and read it back after `shader.c:2106`. The draft
does not, so its cached GS pipelines lose the shape.
J hook commit: `PANVK_DEBUG=gs` sets `geometryShader` on v7 (`panvk_vX_physical_device.c:315`), throwaway like `sw_vs`.

- [x] GS variants enum next to `panvk_vs_variant` (`panvk_shader.h:437`). Put the rasterization VS first and the `main` compute
      shader second: `panvk_shader_hw_variant()` returns `variants[0]`, so it then works for a GS too.
- [x] `panvk_shader_num_variants()` (455) and `panvk_shader_variant_name()` know the GS.
- [x] `MESA_SHADER_GEOMETRY` case in `panvk_compile_shader` (`shader.c:1417`). Order, as in KosmicKrisp (`kk_shader.c:1060-1180`):
      descriptors and I/O lowering, scalarize the GS inputs, `poly_nir_lower_gs`, free `count` and `pre_gs`, `main` becomes
      COMPUTE, `rast` gets `nir_lower_global_vars_to_local` and is compiled as a VERTEX shader.
- [x] `varying_layout` must be built from `rast`, not from the API VS. `compile_shaders` (1693) already looks for a variant with
      stage VERTEX in the stage before the FS, so it finds `rast` without changes.
- [x] `noperspective` inlining (992) is for `rast` only. It tests the NIR stage, so check that it skips the SW VS.
- [x] Image offset (1119-1122) and VS attribute count (1100): choose by API stage, not NIR stage (problem 2).
- [x] Store `poly_gs_info` in the shader, and serialize and deserialize it. Otherwise cached pipelines break.

**2b. Bind it** (`shader.c:2479`, `panvk_cmd_draw.h:185`, `panvk_vX_cmd_push_constant.c:105`, `panvk_vX_cmd_meta.c:174`)
- [x] `state.gfx.gs` with shader, descriptor state and push uniforms; dirty bits for GS and its push uniforms.
- [x] GS case in `panvk_cmd_bind_shader`. It must accept a NULL shader: the runtime unbinds the GS this way.
      **Confirmed 2026-12-12:** with `PANVK_DEBUG=gs`, binding any graphics pipeline (even one without a GS) asserts at
      `shader.c:2732` "Unsupported stage", so no draw at all works with the flag until this is in. Fixed by 2b.
- [x] Push constants: `VK_SHADER_STAGE_GEOMETRY_BIT` marks the GS push uniforms dirty.
- [x] `panvk_vX_cmd_draw.c:967-990`: include the GS in `used_set_mask`, descriptor tables and sysvals.
- [x] vk_meta: save, clear and restore the GS. A clear or blit must not run with the application's GS bound.
- [x] Review 2026-12-12: build the GS push uniforms whenever a GS is bound, like the VS (`jm/panvk_vX_cmd_draw.c:1613`),
      not only when `GS_PUSH_UNIFORMS` is dirty (1622). JM writes sysvals without dirty bits (SW VS job 1349-1352,
      `layer_id` at 1610 marks only the FS), and 2d will set `poly_geometry_params_addr` per draw.
- [x] GS copy-desc job (like `panvk_draw_prepare_fs_copy_desc_job`, jm 1246): `cmd_prepare_shader_desc_tables` only
      allocates the GS tables, nothing fills them. Not needed by `test/gs` (no descriptors); needed before GS CTS (2d or 3).
      Done in 2d: `panvk_draw_prepare_geom_copy_desc_job`, chained after the VS copy.
- Moved to step 3 (not done in step 2): GS dynamic SSBOs: `panvk_vX_nir_lower_descriptors.c:262` asserts "Invalid stage" for GEOMETRY; add
      `PANVK_DESC_TABLE_GS_DYN_SSBOS` (`panvk_shader.h:80-82`) and its sysval next to VS/FS (`panvk_vX_cmd_draw.c:979-989`).
- [x] For 2c: `panvk_cmd_prepare_draw_link_shaders` (jm ~1270) links VS with FS, only when VS or FS is dirty: with a GS it
      must link `rast` with the FS and re-link on GS dirty.

**2c. Use the last vertex stage** (`draw.c`)
- [x] Helper that returns the GS if one is bound, otherwise the VS (`panvk_shader_last_vertex_variant`).
- [x] Go through every `panvk_shader_hw_variant(...vs.shader)`. Of the 21 hits, 8 are CSF (not our GPU) and 1 is the definition:

| Line | Function | With a GS |
|---|---|---|
| `draw.c:415` | `panvk_draw_prepare_varyings` | GS |
| `draw.c:605` | `panvk_draw_prepare_vs_attribs` | VS attributes go to the compute job; `rast` has none |
| `draw.c:789` | `panvk_emit_vertex_dcd` | GS `gs.desc` tables; push uniforms stay `vs.push_uniforms`, built from `rast` in `prepare_draw_layer` (`gs.push_uniforms` is `main`'s, for 2d). Corrected 2026-12-13: this row used to say "the GS push uniforms" |
| `draw.c:876`, `936` | tiler primitive, primitive size | GS |
| `draw.c:1171` | `panvk_cmd_prepare_draw_link_shaders` | GS (`link_shaders` asserts stage VERTEX; `rast` is) |
| `draw.c:1190` | `prepare_draw` | both: descriptor copy and TLS for VS and GS; `draws_use_layers` from the GS |
| `draw.c:1358` | `prepare_draw_layer` | GS |
| `draw.c:1438`, `1509` | the two draw functions | GS |
| `draw.c:1745` | `padded_vertex_count` | GS |
| `panvk_vX_cmd_draw.c:967` | shared state, sysvals | look at each use |

- [x] Topology: the rasterized one is `gs_info.mode` (`panvk_get_raster_prim`; `.prim` in all 4 `CmdDraw*`). `draw->info.prim` feeds most of it, but `draw.c:251`, `427`, `467` and `885`
      read `ia->primitive_topology` directly.

Review of 2c (2026-12-13, Jordan's first version):
- [x] `prepare_draw_layer` (jm 1607) still takes `panvk_shader_hw_variant(vs.shader)`: use the last vertex variant. It
      builds `vs.push_uniforms` (must be `rast`'s FAU layout) and picks IDVS vs vertex+tiler by `vs->info.vs.idvs`.
      Then `panvk_emit_vertex_dcd` uses `vs.push_uniforms` again (2c points it at `gs.push_uniforms` = `main`'s layout).
- [x] `panvk_draw_prepare_fs_rsd` (jm 209-236): also dirty on `gfx_state_dirty(cmdbuf, GS)` (line mode needs the raster prim).
- Skipped (optional): `panvk_vX_cmd_draw.c:970` VS push-uniform dirtiness from the API VS (no effect on JM).
- [x] Nits: continuation indent at jm 262 (7 spaces, 8 wanted); `panvk_draw_prepare_varyings` calls `panvk_get_raster_prim`
      up to 3 times (a local, as in the FS RSD).
- Later: `panvk_emit_vertex_dcd` attributes still point at the API VS table; a GS with images needs `gs.desc.img_attrib_table`.

**2d. Launch it** (`draw.c:1436`)
- [x] `poly_geometry_params`: `poly_geometry_params_init`, then `poly_geometry_params_set_draw`. Sysval for its address.
- [x] Output buffer for the VS: size from `poly_tcs_in_size(vertices * instances, outputs)`.
- [x] Rasterization draw: count and instances from `p->draw`; first vertex and base instance 0.
      Return early when there are no complete input primitives.
- [x] Job order: descriptor copies -> SW VS (compute) -> `rast` (IDVS, or vertex + tiler). Today only `copy_desc_job_id` is a
      dependency; `rast` must depend on the SW VS, and both stages' descriptor copies must come first.
- [x] Job estimate in `prepare_draw` (`4 * layer_count`): add the extra jobs.
- Found in the 2a dump (2026-12-12, `vk-cts/results/gs-step2a-a-compile-quad.txt`):
  - `main` compiles to an empty shader for the static shapes (no side effects, nothing to write): launch it only for
    `POLY_GS_SHAPE_DYNAMIC_INDEXED` (step 3).
  - `rast` reads the VS outputs through `load_vertex_param_buffer_poly` (`poly_nir_lower_gs.c:338`), not only the
    geometry params. Both `poly_vertex_params_addr` and `poly_geometry_params_addr` must be set in the *rast* draw's push
    uniforms; step 1's `panvk_draw_prepare_sw_vs_job` restores the sysvals after the SW VS job.
  - `rast` uses `load_raw_vertex_id` + `vs.raw_vertex_offset` (after `pan_nir_lower_vertex_id`) and `load_instance_id`:
    the rasterization draw's own vertex offset and instance count feed them.

Review of 2d (2026-12-13, Jordan's first version, jm draw only, +271/-19; compiles v6/v7, 0 warnings):
- [x] Input topology: `panvk_draw_prepare_gs_params` (jm 1353, 1364, 1365) and the early return in `panvk_cmd_draw`
      (1904) pass `draw->info.prim`, which 2c made the *raster* prim. poly wants the input prim: `panvk_get_client_prim`.
      (`quad`: POINT_LIST in, TRIANGLE_STRIP out -> N-2 "primitives" instead of N.)
- [x] `draw->vertex_range` and `draw->padded_vertex_count` still hold the API counts from `CmdDraw` (2345-2347); the
      invocation (1921) and the tiler DCD use them. Set them from `params->draw` in gs_params (`padded_vertex_count()` is
      defined at 2290: forward-declare or move it).
- [x] GS bound but `draw->gs.active` false on a direct draw: `prepare_draw` returns VK_SUCCESS (1600) and
      `panvk_cmd_draw` goes on to add jobs from a half-prepared draw. Skip the draw in `panvk_cmd_draw` instead.
- [x] Indirect draws with a GS run `rast` with no geometry params: skip them until step 5.
- [x] Shapes: the `rast` draw is never indexed, so `STATIC_INDEXED` and `DYNAMIC_INDEXED` draw wrong. Skip those draws
      until step 3. The dynamic pieces in 2d are incomplete for step 3 anyway: `main` compiled 1x1x1 but dispatched as
      64-wide groups, `job_task_split` from the grid not the group size, no TLS for `main`, `output_index_buffer` = heap
      base, no `count_buffer_stride`/prefix sum, heap-init job drops the copy-desc dependency (1946-1951).
- [x] Commit split: the SW VS call sites in `panvk_cmd_draw`/`_indirect` belong to the throwaway hook (`37ede032e786`).
      2d edits them (`PANVK_DEBUG(SW_VS) || gs`, output = GS buffer or push constants): give 2d its own GS call site so
      the hook can stay on top and be dropped later without breaking GS draws.
- [x] Nits: job estimate `gs_jobs = 2` (1621) misses the GS copy-desc and heap-init jobs; 1621 indented 4 spaces;
      VS with images + GS: the SW VS job is skipped but the draw goes on (skip it, step 2 has no images).
- OK: GS copy-desc job and its chaining after the VS one, `rast` (vertex/IDVS) after the SW VS, params/sysval
  setup order (gs_params before `cmd_prepare_draw_sysvals` at 1781, so `raw_offset`/`instance.base` = 0 reach `rast`),
  output buffer size, `main` skipped for static shapes.

Second version of 2d (2026-12-13): all items above fixed, dynamic pieces parked for step 3. Left for the commit:
- [x] `panvk_cmd_draw_indirect`: keep only the early return when a GS is bound; the other edits there (GS copy-desc
      chaining, `!draw->gs.active`, the output ternary, `sw_job_id`, `job_before_indirect_helper`) are dead or hook code.
- [x] Split: `panvk_cmd_draw`'s `else if (PANVK_DEBUG(SW_VS) ...)` branch and its `sw` variable go to the hook commit;
      2d keeps `if (draw->gs.active) { ... }` and the `sw_job_id` dependencies.
- [x] Nits: the job-ID comment line has 5 spaces before `*`, `unsigned gs_jobs` is indented 4.
Whitespace left in the first 2d commit `4e90a001451d`, fixed by Jordan's amends (2d now `11352f12cd0e`, hook `570a697c3c9f`):
- [x] The job-ID comment line now has 3 spaces before `*` (4 like its neighbours); the `(1 + gs_jobs ...` continuation
      went from 10 to 11 spaces (keep 10).
- [x] `panvk_cmd_draw`: no blank line between `: 0;` and the GS copy-desc `if`, nor between the GS block's `}` and
      `if (draw->jobs.frag_copy_desc.gpu)`.
- [x] Hook (then `bfb90e77ebe0`, throwaway): the `else` branch's continuation lines and the `pan_jc_add_job` under
      `if (sw_job.gpu)` are under-indented; its message still says GS binding and dispatch are pending.

**Finding 2026-12-13: triangle-input GS are never static in poly.** `poly_vertex_id_for_tri_class` (libpoly, built from
`cl/geometry.cl:79`) is precompiled NIR with if/else on the (dynamic) input topology and `flatshade_first`;
`lower_gs_inputs` inlines it at every `gl_in[i]` read, so the emits are no longer in the start block and
`evaluate_topology` (`poly_nir_lower_gs.c:1061`) picks `DYNAMIC_INDEXED`. Line input likewise. Confirmed in the `pass` dump
(`vk-cts/results/gs-step2d-a-compile-pass.txt`: `rast` decodes `vertex_id >> 2` + `primitives_log2`, `main` non-empty).
Same in upstream `main` and MR 38401, so asahi/KK also go dynamic here. Consequence: step 2 (static shapes) covers
point-input GS only; `pass`, `wire`, `two`, `strip`, `inst`, `primid`, `gs_then_plain` move to step 3.
Possible later optimization (src/poly, upstream discussion): `nir_opt_peephole_select` in poly's cleanup loop
(`poly_nir_lower_gs.c:1291-1310`) so straight-line triangle-input GS can stay static.

Suggested commits: 2a, 2b + 2c (no behaviour change without a GS, so run the full regression list here), 2d.

**Check: `panvk13/test/gs/` (written 2026-12-12)**, 12 cases, each a 64x64 image compared with lavapipe (`ref/`):
`plain` (no GS), `quad` (point -> 4-vertex strip, PER_PRIM), `pass` (PER_INSTANCE), `wire` (triangle -> line strip,
PER_PRIM), `two` (2 triangles per input), `points` (point -> 2 points, no point size), `strip` (strip input), `inst`
(3 instances, firstVertex 3, firstInstance 2, junk where an ignored base would read), `primid` (`gl_PrimitiveIDIn`),
`gs_then_plain` and `plain_then_gs` (stale state, one command buffer), `cache` (export + import a VkPipelineCache, must be
a cache hit). A pixel off by one along an edge is accepted (yellow in `out/NAME-diff.ppm`); anything else fails.
- [x] Written; lavapipe passes against its own references (except `cache`: lavapipe exports an empty cache).
- [x] On the Mali, `plain` is pixel-identical to lavapipe (4096/4096 exact), so the comparison is strict.
- [x] `--compile` (no submits) with 2a + `PANVK_DEBUG=gs`: all 11 GS pipelines compile, cache round trip = hit.
- [x] Step 2's cases PASS with `PANVK_DEBUG=gs,sync` (`install-step2d`, 2026-12-13): `plain`, `quad`, `points`, `cache`,
      `plain_then_gs`, all exact. The other 7 have triangle input, so poly makes them dynamic: moved to step 3.

    cd ~/Documents/AI_Projects/panvk13/test/gs && ./build.sh
    VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json ./gs_test --ref ref      # references (CPU only), already in ref/
    PANVK13_ICD=$I PANVK_DEBUG=gs,sync MESA_SHADER_CACHE_DISABLE=true ../../panvk13 ./gs_test [--compile] [case...]
    # exit 0 = all PASS, 1 = a case failed, 2 = setup error, 3 = flag missing (then only `plain` runs)

The throwaway flag is `PANVK_DEBUG=gs` (sets `geometryShader` on v7), in the hook commit `578ecad526c6` with `sw_vs`.

## Step 3: indexed input, indexed and dynamic shapes

- [x] Indexed direct draws: index address, size and range in `poly_vertex_params` (done in step 1 for the SW VS, reused here).
      `CmdDrawIndexed` takes the direct path when a GS is bound; `panvk_set_sw_index_buffer` fills the SW VS's index fields.
- [x] `STATIC_INDEXED`: upload `gs_info.topology[]` as an 8-bit index buffer, draw with restart on, vertex range = largest index + 1.
- [x] `DYNAMIC_INDEXED`: allocate the index buffer (`p->draw.index_count * 4` bytes), dispatch `main` after the SW VS over
      (primitives, instances), then draw 32-bit indexed with restart on. `rast` depends on `main`.
- [x] Vertex range for the dynamic shape: `pot(vertices_out) * pot(primitives) * instances` (was written `pot(max_indices)` here;
      poly's `calc_unrolled_index_id` uses `vertices_out`, and Jordan fixed the same slip in the `geometry.h` comment).
- [x] Memory limit (problem 4): decided 2026-12-13 (Jordan's code): refuse, no splitting. Draws whose counts overflow 32 bits
      or whose SW VS output + indices + raster varyings exceed `PANVK_POLY_HEAP_SIZE` (128 MiB) set
      `VK_ERROR_OUT_OF_DEVICE_MEMORY` on the command buffer. Was: decide between splitting the draw into primitive batches and refusing above a size. Splitting
      must keep `gl_PrimitiveIDIn` right.
- [x] GS instancing (`invocations = N`): poly handles it inside the shader; the test group `instanced` covers it.
- [x] Descriptors, textures and images in the GS: the `output_vary_by_*` tests. GS images: `rast` and `main` use
      `gs.desc.img_attrib_table`.
- [x] From step 2 (implemented; no test in the list uses one): GS dynamic SSBOs: `panvk_vX_nir_lower_descriptors.c:262` asserts "Invalid stage" for GEOMETRY; add
      `PANVK_DESC_TABLE_GS_DYN_SSBOS` (`panvk_shader.h:80-82`) and its sysval next to VS/FS (`panvk_vX_cmd_draw.c:979-989`).
- [x] From step 2: the 7 triangle-input `test/gs` cases PASS (`pass`, `wire`, `two`, `strip`, `inst`, `primid`,
      `gs_then_plain`). Today they draw nothing (dynamic shape skipped).

**Check:** `dEQP-VK.geometry.{basic,emit,input,instanced,varying}.*`: 14 + 23 + 28 + 24 + 5 = 94. Adjacency and restart cases may
wait for step 4; list them by name here when we get there. `basic.side_effect_*` should report NotSupported.

Result 2026-12-13 (first version, `install-step3`, `PANVK_DEBUG=gs`, `vk-cts/lists/gs-step3.txt`, results in
`vk-cts/results/gs-step3-cts/`): 84 Pass, 10 NotSupported, 0 Fail/Crash, 0 GPU faults. All 13
`input.triangle_strip_adjacency` cases already pass. NotSupported: `basic.side_effect_with_{condition,degenerate}`
(`vertexPipelineStoresAndAtomics`, expected) and 8 `instanced.draw_*_instances_{64,127}_geometry_invocations`
(`maxGeometryShaderInvocations` = 32; poly runs invocations in the shader, so raising it is a step 6 limits decision).
`test/gs`: 12/12 exact. Flag off: `gs-check step3` 0 of 5935 changed, layer test 18/18, 0 faults. 33 objects, 0 warnings.

Review of step 3 (2026-12-13, Jordan's first version):
- OK: `gs_params` checked against poly (`set_draw`, index encoding, `poly_pad_index_gs` fills every slot with -1, `main` writes
  no count buffer without XFB); `draw->info` rewritten after the SW VS index fields are taken; GS descriptors lowered
  before the split, so `main` and `rast` both use `GS_DYN_SSBOS`; PrimitiveID varying fix (a GS writing
  `gl_PrimitiveID` used to get a format-less descriptor at offset 0 of the general buffer); copy-desc chaining across draws.
- Found by Jordan, pre-existing upstream: `pan_jc_add_job` replaces `global_dep` with the previous tiler job for IDVS
  (`pan_jc.h`), so IDVS draws after the first in a batch never waited for their copy-desc (or SW VS) job. Fixed in the
  direct path by passing it as `local_dep`.
- [x] Same bug in `panvk_cmd_draw_indirect` (jm ~2239): `prev_job` (the indirect helper, which rewrites the IDVS job's
      descriptor) is `global_dep`, so it is dropped; the vertex path next to it passes `suppress_prefetch`. Every non-GS
      `CmdDrawIndexed` goes through here. Suggest `local_dep = prev_job` and suppress prefetch, in its own commit with the
      direct-path fix (an upstream candidate on its own).
- [x] At commit time: `panvk_vX_physical_device.c` limits use `PANVK_DEBUG(GS)`: they belong in the hook commit until step 6.
- [x] GS branch of `panvk_cmd_draw` adds the SW VS job without checking `sw_job.gpu` (2d had the check); safe only because
      `gs_params` rejects the same cases first. Add `assert(sw_job.gpu)`.
- Optional, left as is: `state.gfx.gs.push_uniforms` (meta save/restore) and the `GS_PUSH_UNIFORMS` dirty bit are no
      longer read (main's push uniforms are built per draw).
- Nits, left as is: `PANVK_POLY_HEAP_SIZE` is used as a budget though nothing comes from the poly heap (comment or own name);
      optionally `assert(!info->multistream)` next to the dynamic vertex range (no stream multiplier in it).
- Step 4: the tiler assert (GS writes PrimitiveID and FS reads it) marks the case step 4 must handle.
- Later (performance): `main` and the SW VS dispatch 1-thread workgroups.
- Suggested commits: IDVS dependency fix (both paths); poly (comment + `vertex_id_stride`); GS dynamic SSBOs;
  PrimitiveID discard; JM indexed + dynamic GS launch; limits into the hook.

## Step 4: layers, primitive ID, adjacency, restart

State before step 4 (2026-12-13, committed step 3, `install-step3a`, `PANVK_DEBUG=gs`): `lists/gs-step4.txt` (106) gives
12 Pass, 91 Fail, 1 Crash, 2 NotSupported, 0 GPU faults (`results/gs-step4-pre/`). `layered.*`: only the 10
`render_to_default_layer` cases pass, i.e. a GS `gl_Layer` write is ignored and everything lands in layer 0.
`in_block.primitive_id` aborts (the step 3 tiler assert); `in_block.primitive_id_in_restarted` fails (4d).
NotSupported: `in_block.point_size` (feature), `primitive_id.matching` (needs tessellation). Adjacency without a GS
(`lists/gs-step4-adj.txt`): 40 `rasterization.primitives.no_stipple.*adjacency*` abort in `translate_prim`; the
`primitive_restart_index` cases need `VK_EXT_primitive_restart_index` (NotSupported).

**4a. `gl_Layer`**
- [x] `lower_layer_writes` (`shader.c:226`) already runs on every stage except fragment, at the *end* of the shader. For a GS
      that is wrong: it must cull at each `EmitVertex()`. Running it there, before poly, also avoids the lowered-I/O problem.
      Use a `bcsel` on the position rather than an `if`: control flow before the emits would make every GS that writes
      `gl_Layer` `DYNAMIC_INDEXED` (poly's static check wants the emits in the start block).
      Done `57fc60695f91`: `bcsel` on the position at each `emit_vertex`; all 100 `layered.*` pass.
- Not needed on v7 (2026-12-13): `shaderOutputLayer` is v10+ only (`physical_device.c:436`), so no application VS
      writes `gl_Layer` here. Was: The SW VS inherits it too: it runs in `panvk_preprocess_nir` (`shader.c:434`), before the variants split. A VS that
      writes `gl_Layer` before a GS would then cull by layer instead of passing the value on to the GS (found 2026-12-11).
- [x] If the pass leaves the `layer_id` sysval in `rast`, `draw_layer_count` and `draws_use_layers` (steps 0a, 0b) then work
      once they look at the last vertex stage.
- [x] SW VS and `main` run once per draw; only `rast` repeats per layer (already so: both are added before the layer loop).

**4b. `gl_PrimitiveID`**
- [x] Without a GS: the hardware primitive index (`draw.c:888-895`). Feature-gated today, so test it. Tested in the extra
      list: `pipeline.*.misc.implicit_primitive_id` (3) and `rasterization.culling.primitive_id` pass.
- [x] With a GS: the FS must read what the GS wrote, as a flat varying. `draw.c:887` asserts that the VS never writes it.
      An FS compiled without knowing the previous stage (pipeline libraries, shader objects) needs a plan.
      2026-12-13: v7 has no `Primitive Index Override` (v9 bit 0:14; v7's bit 0:14 is `Primitive Index Writeback`), so
      MR 38401's approach does not apply. GPL fast linking is exposed, so decide at draw time: FS
      `load_primitive_id` -> `bcsel(sysval, flat varying PRIMITIVE_ID, hardware ID)`; PRIMITIVE_ID generic (not ATTRIBS)
      on v7 in `pan_nir_collect_varyings.c:355`; let it through `link_shaders`' special-varying skip (`shader.c:2665`);
      sysval set when `rast` writes PRIMITIVE_ID; drop the assert (`jm draw.c:1006`). Done `ce3240e8ee51`, `d4d65fd49c2b`.
- [x] `gl_PrimitiveIDIn` in the GS, also with restart (`in_block.primitive_id`, `primitive_id_in_restarted` pass).

**4c. Adjacency**
- [x] With a GS: poly maps the vertices (`poly_vertex_id_for_*_adj_class`).
- [x] Without a GS: the extra vertices must be ignored. `draw.c:856-863` passes the adjacency modes to the hardware; test that v7
      really skips them. Tested 2026-12-13: it cannot; v7 has no adjacency draw modes (`v7.xml:51`), `translate_prim`
      maps them only for v9+ and aborts (40 `rasterization` cases). Rewrite the draw: line strip adj = line strip,
      first + 1, count - 2; the others need an index list of the non-adjacent vertices (CPU for non-indexed draws, a
      small v7 gather kernel for indexed ones, or defer indexed until after step 5). Done `c19174c21a20` (CPU rewrite +
      one-thread `panlib_gather_adjacency`); `gs-step4-adj` 40 Pass + 304 NotSupported.
- [x] With a GS: already passes (all 13 `input.triangle_strip_adjacency` and the adjacency `basic_primitive` cases, step 3).

**4d. Primitive restart on GS input**
- [x] v7 kernel around `poly_unroll_geometry` (`src/poly/cl/restart.h:167`). It writes an indirect draw, so a *direct* draw with
      restart becomes an indirect one. **Doing step 5 before 4d is probably easier.** Done before step 5 after all:
      `d0cb5fea6d3c` (poly split) + `895082484242` (`panlib_gs_unroll_restart`, grids patched on the GPU).
- [x] Subgroups are 8 wide here. `restart.h` reads the size at run time, but do not use `poly_prefix_sum` (hardcoded to 32).
      `KERNEL(8)` = one subgroup, so `poly_work_group_first_true` uses only the ballot; no prefix sum, no broadcast.

**Check:** `dEQP-VK.geometry.{layered,builtin_variable}.*`: 100 + 6 = 106. `in_block.point_size` stays NotSupported.
Plus `lists/gs-step4-adj.txt` for adjacency without a GS.

## Step 5: indirect draws

State before step 5 (2026-12-14, committed step 4): `panvk_cmd_draw_indirect` returns at its first line when a GS is
bound (`jm/panvk_vX_cmd_draw.c:2112`), so `vkCmdDrawIndirect` / `vkCmdDrawIndexedIndirect` with a GS draw nothing.
`multiDrawIndirect` and `drawIndirectCount` are v10+ only (`physical_device.c:320, 387`), so only single draws.
CTS has almost nothing for GS + indirect (`robustness.index_access.*_vert_geom_frag`, needs robustness features);
the check is mainly `test/gs` run indirectly (Claude adds `--indirect`).

Plan (survey 2026-12-14). Reuse: 4d's `panlib_gs_patch_compute` (SW VS, `main`), the existing indirect helpers for
`rast` (`panlib_draw_[indexed_]indirect_helper` already NULL the jobs, allocate varyings from the heap per layer and
patch invocation, `offset_start`, `instance_size`, `PRIMITIVE.indices/index_count` and the VS sysvals), and poly's
`poly_gs_setup_indirect_inner` (`src/poly/geometry.h:607`: set_draw on both param blocks, index offset, VS output buffer
and dynamic index buffer from the heap).
- [x] 5a. SW VS base instance in the shader, not the descriptor: `lower_sw_vs_input_intr` (`shader.c:1502`):
      `instance_elem = base_instance + (divisor ? iid / divisor : 0)` with `load_sysval(b, graphics, 32,
      vs.base_instance)`; drop `offset += draw->sw.base_instance * stride` (`jm draw.c:795`). Needed because
      firstInstance is only known on the GPU. Testable alone: `swvs_test` (sw_vs), `test/gs`. Done as planned.
- [x] 5b. Kernel `panlib_gs_setup_indirect` (KERNEL(1)): reads the command (indexed: first index cmd[2], vertexOffset
      cmd[3], firstInstance cmd[4]; else firstVertex cmd[2], firstInstance cmd[3]); drops the draw (count = 0) if
      `log2c(count) + log2c(instances) >= 32` or `prims * instances * max_indices > UINT32_MAX`; calls
      `poly_gs_setup_indirect_inner(.., is_prefix_summing = false, ..)`; writes the SW VS `vs.first_vertex` and
      `vs.base_instance` push words (addresses from the CPU, 0 = unused); for DYNAMIC writes the rast index bounds
      `{0, range - 1}` with `range = (vertex_id_stride << primitives_log2) * grid[1]`, or `{1, 0}` when
      `input_primitives == 0` (range 0 -> NULL jobs, as in the gather).
      Written, plus a heap check (drops the draw when VS outputs + GS indices + all layers' varyings do not fit).
      **Open (2026-12-14):** the estimate pads with `pan_padded_vertex_count(range)` (`draw_helper.cl:518`) but the
      raster helper first aligns to 4 for IDVS when instanced (`padded_vertex_count(.., idvs)`). STATIC_PER_INSTANCE /
      STATIC_PER_PRIM / STATIC_INDEXED ranges that are not a multiple of 4 are underestimated by up to 4/3 (3 -> 4):
      `test/gs heap_tri` (10^6 x point -> triangle) = 128 MB estimated, `FATAL: GPU heap overflow, allocating size
      64000000, at offset 96000128`, VK_ERROR_DEVICE_LOST. Fix: `pan_padded_vertex_count(ALIGN_POT(range, 4))`.
      Fixed by Jordan (committed in `09f642c419d1`); `heap_tri` passes.
- [x] 5c. CPU (`panvk_draw_prepare_gs_params`, indirect branch): no count checks; vp init + whole index buffer
      (range = size / index size); params init; STATIC_INDEXED topology upload + CPU-written bounds `{0, static_range-1}`;
      rast `draw->info`: `indirect.buffer_dev_addr = geometry_params.gpu + offsetof(struct poly_geometry_params, draw)`
      (5 words = VkDraw[Indexed]IndirectCommand with zero vertexOffset/firstInstance); DYNAMIC index buffer = heap
      base, size 4, restart on; STATIC_INDEXED = topology, size 1; others non-indexed. SW VS job built with 1x1
      placeholder counts; `panvk_draw_prepare_sw_vs_job` must return its push address so the sysval addresses can be
      computed (`shader_uses_sysval` + `shader_remapped_sysval_offset`, as the indirect helpers do for the HW VS).
      Done as `panvk_draw_prepare_gs_indirect_params` (jm 1377).
- [x] 5d. Job graph (`panvk_cmd_draw_indirect` GS branch): drop the early return; return if `!draw->gs.active`; after
      init heap + copy desc: setup kernel -> patch SW VS grid -> SW VS -> patch main grid -> main (all patched jobs with
      `suppress_prefetch`); skip the adjacency gather and the min/max search; per layer, the existing helper with
      `cmd = &params.draw`, index buffer/size from 5c, bounds from 5b/5c, `attrib_bufs_valid = attribs_valid = 0`
      (rast has no vertex inputs), `job_before_indirect_helper` = the `main` (or SW VS) job. Suggest factoring the GS
      compute block of `panvk_cmd_draw` (`jm draw.c:1983-2040`) into one function used by both paths. Done:
      `panvk_add_gs_jobs` (jm 2067), used by both paths.
- [x] 5e. Restart + indexed indirect: count unknown on the CPU, so unroll into the heap: lane 0 calls
      `poly_setup_unroll_for_draw` (`restart.h:135`) into a 5-word out_draw, `barrier(CLK_GLOBAL_MEM_FENCE)`, every
      lane computes `out_ptr = heap->base + out_draw[2] * 4` (NOT `poly_unroll_geometry`: its `sub_group_broadcast`
      is a subgroup-8 CLPER, which asserts for v7 precompiled kernels), `poly_unroll_geometry_into`, lane 0 writes
      out_draw[0]. Then 5b reads out_draw as an indexed command (index buffer = heap base, size 4, range = heap / 4,
      prim = `u_decomposed_prim`, params initialised with the decomposed prim as in 4d). Done as
      `panlib_gs_unroll_indirect` (KERNEL(8), one lane checks heap space and allocates); `restart`, `restart32` pass.
- [x] 5f. Heap and batch split: a GS indirect draw takes VS outputs + GS indices + varyings per layer from the 128 MiB
      heap; the split (`job_index > 5 * 1024`, `jm draw.c:2366`) can let many big GS draws overflow it, and overflow
      aborts (GPU fault). Split earlier for GS indirect draws (threshold from a stress test) and optionally make 5b drop
      draws that do not fit instead of aborting. Job budget in `prepare_draw` still holds (9 + 3L <= 7 + 5L for L >= 1).
      Done differently: each GS indirect draw gets its own batch (split before it if the heap is in use, always
      after), and 5b drops draws that do not fit. Batches run one after another (`queue->sync`), so the per-batch
      heap reset is safe. With the unroll job the budget is 10 + 3L <= 8 + 5L (the `>=` gives one spare): holds.
      Cost: one fragment job (tile load/store) per GS indirect draw; fine for now.
- Secondary command buffers: no issue on JM. They are recorded with `vk_cmd_enqueue` and replayed into the primary
      (`panvk_vX_device.c:471`), so `cmd_init_poly_heap`'s secondary branch never runs there (corrected 2026-12-14).

**Check:** (test side done 2026-12-14: `--indirect`, 15 new cases, 27 in all) `test/gs --indirect` (every case through indirect draws, same lavapipe refs) plus new cases: nonzero
firstVertex / vertexOffset / firstInstance with a per-instance attribute, zero vertex and zero instance counts,
indexed indirect with restart, layered, a command written by a compute shader, and a many-draw heap stress. Then all
step 3/4 lists with the flag on, `swvs_test`, and `gs-check`.

## Step 6: expose it, opt-in

- [x] Environment variable, off by default, for example `PANVK_G52_GEOMETRY`, v7 only. Sets `geometryShader`
      (`panvk_vX_physical_device.c:315`). Keep `shaderTessellationAndGeometryPointSize` false (342, problem 5).
      Keep `multiviewGeometryShader` false too: on v7, `load_view_index` asserts the stage is not COMPUTE
      (`panvk_lower_sysvals`), and the SW VS is a compute shader.
      **Done 2026-12-14** (tested as `install-step6a`; committed `09e91502d521`): `PANVK_G52_GEOMETRY` (DEBUG_GET_ONCE_BOOL_OPTION) through
      `panvk_geometry_shader_enabled()`; both features still false (`:352`, `:387`).
- [x] Limits (955-959), starting at the Vulkan minimums: 32 invocations, 64 input and 64 output components, 256 vertices, 1024
      total output components. **Done 2026-12-14** (tested as `install-step6a`; committed `09e91502d521`): 32/64/64/256/1024 when the switch is on, else 0
      (`:965-969`).
- [x] Remove the throwaway debug hooks from steps 1 and 2. **Done 2026-12-14** in the tree: `sw_vs`/`gs` debug
      flags, the `PANVK_DEBUG(SW_VS)` compile path and the plain-draw SW VS blocks are gone (no references left);
      hook commit `893cf8b7a706` is dropped when 6 and 7a are committed. `swvs_test` needs the hook: only with SWVS=1.
- [x] All 200 `dEQP-VK.geometry.*`, then the 5935-test baseline with the switch off *and* on, then `vk13_test`.
      **Done 2026-12-14** on `install-step6a`: gs-step3 84 Pass/10 NotSupported + gs-step4 104/2 = all 200, 0 fail;
      baseline 0 of 5935 changed with the switch off and with it on; `vk13_test` 8/8 PASS off and on; 0 faults.
- [x] Turning the feature on also enables GS tests elsewhere (`binding_model.shader_access`, `pipeline.*`, `synchronization*`,
      `draw.*`). Claude makes a sample list; the full set is far too long for this board.
      **Done 2026-12-14** on `install-step6a`, switch on: `vk-cts/lists/gs-step6-sample.txt` (1538; v1 had 306
      `draw.*.multi_draw` picks that need VK_EXT_multi_draw, replaced by 356 from glsl, ycbcr, renderpasses, clipping,
      rasterization, robustness, draw non_line): 429 Pass, 0 fail, 0 faults. NotSupported = features panvk lacks
      (vertexPipelineStoresAndAtomics, a second queue family, tessellation, ClipDistance, some YCbCr formats, polygon
      modes, shaderTessellationAndGeometryPointSize, longVector, float64), not the switch.
- [x] 32-bit build (`x86-mesa-panvk/build-i386-gs.sh`), FEX tests, and a size/offset comparison of every CPU/GPU struct.
      Done 2026-12-15 on `158391293ccc` (release builds, `panvk13/build-step7-release.sh`): the 29 CPU-written GPU structs
      have the same offsets and sizes on i386, x86_64 and arm64 (clang record layouts, real build flags); under FEX both
      arches pass vk13_test (switches off/on), fp16, `test/gs` and `test/tess` 14/14 on the Mali, 0 faults
      (`x86-mesa-panvk/README.md`, last section).
- [ ] DXVK: with the feature on, turn off the probe layer's GS replacement and check the Portal 2 menu and HUD.
- [ ] Then decide about installing it system-wide and about upstream (Jordan).
      Install decided 2026-12-15 ("system wide steam and all for all upgrades"): Steam copies installed; system =
      root step 310 (Jordan runs it), which also sets both switches for every login. Upstream: still open.

## Step 7: tessellation (added 2026-12-13)

Jordan asked for this on 2026-12-13, to be done after geometry shaders. The G52 has no tessellation hardware, so this does it
in software, the way Honeykrisp (`src/asahi/vulkan`, `tessellationShader = true`) does with the same `src/poly` code.

**Why it matters:** DXVK reports D3D11 feature level 11_0 only if all four of these are on:
`drawIndirectFirstInstance`, `fragmentStoresAndAtomics`, `multiDrawIndirect` and `tessellationShader`. Otherwise it caps
at 10_1. The source is `D3D11DeviceFeatures::GetMaxFeatureLevel`, `src/d3d11/d3d11_features.cpp`, DXVK master, read
2026-12-13. On v7 the first two are already true. `multiDrawIndirect` is `PAN_ARCH >= 10`, so it is false on the G52, and
`tessellationShader` is false. Unreal Engine 4 games, Astroneer among them, need 11_0 to start at all ("A
D3D11-compatible GPU (Feature Level 11.0, Shader Model 5.0) is required"), whether or not they tessellate. Zink needs
tessellation for GL 4.0. The DirectX 9 targets (Half-Life, Half-Life 2, Portal, Portal 2) don't need it.

**What `src/poly` already has:**
- `nir/poly_nir_lower_tess.c`: `poly_nir_lower_tcs` (TCS to compute, writes patch outputs to memory) and
  `poly_nir_lower_tes(nir, to_hw_vs)` (TES as a hardware VS, or as a software VS that feeds the GS).
- `cl/tessellation.cl` + `cl/tessellator.h` (~1600 lines): the tessellator, which makes the domain points and the index
  buffer. It is already in `cl/meson.build`.
- `tessellator.h`: `struct poly_tess_params` and the partitioning/winding enums.
- How Honeykrisp uses it: `hk_shader.c:1129` (TES) and `:1348` (TCS), `hk_cmd_draw.c:1268` (`hk_upload_tess_params`) and
  `:3090-3116` (draw path).

**Pieces** (line numbers are from the 2026-12-13 working tree, with 2b/2c uncommitted):
- [x] 7a `multiDrawIndirect` on JM, separate from tessellation and small. `CmdDrawIndirect` and `CmdDrawIndexedIndirect`
      assert `drawCount == 1` (`draw.c:2162`, `:2194`). Loop over the draws on the CPU with `stride`, then set the feature
      (`panvk_vX_physical_device.c:320`) and `maxDrawIndirectCount` (`:993`) for v7. Check: the multi-draw indirect tests
      in `dEQP-VK.draw.*` (Claude makes the list), then the 5935 baseline. Can be done before or after the GS steps.
      **Done 2026-12-14** (tested as `install-step6a`; committed `632681fa1757`): CPU loop `panvk_cmd_draw_indirect_array` + v7 `draw_id` sysval,
      `multiDrawIndirect` and `maxDrawIndirectCount` UINT32_MAX on v7 (not behind the switch). `lists/mdi-7a.txt`
      427 Pass/125 NotSupported/0 fail (was 321/231), baseline 0 changed, `test/gs` 6 mdi cases pass in all modes.
      Left (2026-12-15): nothing in 7a itself. The 125 NotSupported are 65 "exclusive compute queue" + 60
      `VK_KHR_draw_indirect_count` (drawIndirectCount, v10+ only, not needed for 11_0). Ships with step 6: the 32-bit/FEX
      build and the install decision cover it too. The commit has no message body (Jordan may reword).
- [x] 7b TCS and TES as stages in panvk: compiling and linking shaders, descriptor and push-constant handling for the two
      stages, and dynamic `patchControlPoints`. The TCS uses `poly_nir_lower_tcs`. The TES uses `poly_nir_lower_tes`, as
      a hardware VS with no GS and on the step 1 software path with a GS.
      **Committed `158391293ccc` (2026-12-15):** written (`panvk_compile_tess_shader`, TCS/TES binding, TES dynamic
      SSBOs, dynamic `patchControlPoints`). Open: bug 1 (meta ops drop the TCS/TES) and bug 2 (no relink on a VS-only
      change, upstream), both shown by `test/tess`. 2026-12-15 02:43: bug 1 fixed in the tree (meta saves/restores
      TCS/TES, uncommitted, scripted); bug 2 still open. Both fixed in `158391293ccc` (bug 2: the relink condition
      also checks the VS dirty bit, `jm/panvk_vX_cmd_draw.c:1832`).
- [x] 7c Tessellator kernels compiled for v7 and their launch: the same route as the step 5 GS kernels, plus a
      `poly_tess_params` upload (partitioning, winding, point mode, output primitive).
      **In `158391293ccc`:** `libpan/tessellator.cl` (setup, isoline/tri/quad count + generate, a one-thread prefix sum,
      `panlib_tess_patch_compute`) + the params upload; works on the board (`test/tess` controls pass). Open:
      `pan_compile.c` makes every v7 libpan kernel `MESA_SHADER_KERNEL`, including Gallium Panfrost's. Checked
      2026-12-15: all 22 existing v7 kernels change only the stage field (5 -> 0xe), same machine code; a GL ES smoke
      test (256 KiB `panlib_copy_mem` copy + indirect dispatch) passes on the G52. The change still covers every v7 kernel.
- [x] 7d JM job chain per draw: TCS compute job → tessellator jobs (count, prefix sum, generate) → TES draw through the
      step 5 indirect path. Plus indirect tessellated draws.
      **In `158391293ccc`:** `panvk_tess_prepare_frontend` + `panvk_cmd_draw_tess`, one batch per tessellated draw, TES
      drawn as a non-indexed indirect draw; direct, indexed, indirect and with a GS run. Open: bug 3 (isolines ignore
      lineWidth, raster prim without a GS). 2026-12-15 02:43: fixed in the tree (`panvk_draw_raster_prim`, uncommitted). In `158391293ccc`, which also uses it for the
      tiler point-size check (`:1029`).
- [x] 7e Expose it opt-in like step 6, v7 only. Start at the Vulkan minimum limits. Keep
      `shaderTessellationAndGeometryPointSize` false (problem 5).
      **In `158391293ccc`:** `PANVK_G52_TESSELLATION=1`, v7 only, point size false as asked, but the limits are not the
      Vulkan minimums this box asks for: TCS per-vertex in/out and TES in/out are 128 (minimum 64), TCS total output
      4096 (minimum 2048); generation level 64, patch size 32 and per-patch output 120 are the minimums.
      2026-12-15 02:43: set to the minimums in the tree; in `158391293ccc`.
- [x] 7f Checks: a `dEQP-VK.tessellation.*` sample (Claude makes the list; the group is large), then the baseline with
      the switch off and on, then DXVK's reported feature level.
      **Partly, by the session that wrote the WIP, on its own build only:** tess sample 265 = 140 Pass/125 NotSupported/0
      fail, descriptors 55 = 31/24/0, two 5935 baselines 0 changed. Still to do after the fixes: gs-check + gs-flagon on a
      frozen build, the sample again, `test/tess`, DXVK's feature level.
      2026-12-15, on a frozen build of the WIP (HEAD `632681fa1757`, `build/g52-review.iECtP1`), with geometry on and
      tessellation off/on: both 5935 baselines 0 changed (4061/1730/144), `vk13_test` all pass, the two lists again
      140/125/0 and 31/24/0, `test/tess` as before, 0 faults. Not run: the baseline with every switch off. DXVK v2.0:
      its feature-level count goes 10_1 -> 11_0 with tessellation on, but D3D11 device creation fails in both modes
      (maximum feature level 0) because panvk v7 has no transform feedback / geometry streams (see Astroneer below).
      **Done 2026-12-15 on `158391293ccc`** (`install-step7-tess`, clean tree, 0 warnings): switches off 5935 baseline 0
      changed + layer test; GS on `test/gs` all pass (2 KNOWN upstream instancing), geometry/mdi/step6 lists 0 fail,
      5935 0 changed; GS + tess on `test/tess` 14/14, tess sample 140/125/0, descriptors 31/24/0, 5935 0 changed;
      0 faults throughout. DXVK level: not rerun (the fixes don't touch features; device creation fails anyway).

**Risks:** speed (each tessellated draw adds at least three compute passes and memory traffic), the poly heap size, and
the 500 ms job limit at high tessellation levels (problem 7).

**Astroneer** (Unreal Engine 4, x86-64 Windows, so it runs through Proton and DXVK under FEX):
- Steps 6 and 7 together would get it past the feature-level check.
- **Found 2026-12-15:** DXVK v2.0 creates no D3D11 device at all here: it needs transform feedback and geometry
  streams (`VK_EXT_transform_feedback`), which panvk v7 does not expose, so even 10_1 fails with or without steps 6-7.
  D3D9 games (Portal 2) are not affected. This is a blocker before 11_0 matters.
- A second blocker this plan doesn't cover: this G52 has no BC4-BC7 textures (`dxvk-probe/README.md`: the probe layer
  only reports them, `has_texture_compression_bc`, `panvk_vX_physical_device.c:291`). Desktop UE4 games normally ship
  BC5 normal maps and BC7 textures. Those would need decompressing on upload, which would be a separate project.
- Its stated minimum is a discrete GPU with 1 GB, far above the G52, so expect a very low frame rate even if it renders.
- Cheaper first test, before 7b-7f: the probe layer already reports and strips missing features for DXVK. Add
  `tessellationShader`, and `multiDrawIndirect` once 7a is in (without 7a only the first of a multi-draw would be drawn).
  Then log whether the game creates hull/domain shaders and which BC formats it uploads. The result shows how much of
  7b-7f and BC decoding the game really needs.

## Step 8: BC4/BC5 textures (added 2026-12-29)

Jordan, 2026-12-29: "I want to add BC4/BC5 support to the driver". A new session does this step; it may take a while.
Same rules as steps 1-7: Jordan writes all of `src/panfrost` (and any shared `src/vulkan` helper), Claude gives
locations, reviews, builds, writes tests outside Mesa and runs the CTS. Line numbers: `158391293ccc`.

**Why.** DXVK games store normal maps as BC5 and masks as BC4. Astroneer created 70 BC textures in run 8 (its
`.objs` list): **59 BC5, 7 BC4**, 3 BC6H, 1 BC7. Until now the probe layer stands in for BC4-BC7 with flat EAC/ASTC
blocks (`dxvk-probe/README.md`, items 5-10), so every surface lacks detail.

**What the hardware has.** Read from this board's Mali on 2026-12-29 (`DRM_PANFROST_PARAM_TEXTURE_FEATURES0`,
`/dev/dri/renderD129`): `0xf7fe03fe`. It has all seven ETC2/EAC formats, ASTC 2D/3D LDR and HDR, and BC1-BC3.
**It lacks BC4, BC5, BC6H and BC7** (bits 10-16). panvk already maps the formats (`src/panfrost/lib/pan_format.c:253-256`,
`FMTC(RGTC1/2_*, BC4/BC5_*, R16/RG16_*)`) but hides them, because `format_is_supported()`
(`panvk_physical_device.c:871`) checks each compressed format's `texfeat_bit` against that register. So this is
emulation, not a switch.

**Proposed design** (Jordan decides). Emulate the way RADV does ETC2 and ASTC: `src/vulkan/runtime/vk_texcompress_etc2.c`
(its header lists the rules an emulated format must keep), `radv_image.c` `radv_image_get_plane_format()`,
`meta/radv_meta_etc_decode.c`; ANV has `anv_astc_emu.c`; lavapipe also uses the ETC2 helper. The image keeps the raw
blocks in plane 0 and gets a hidden decoded plane. Every write into the image runs a small decode job, and sampled
views point at the decoded plane.

- [ ] 8.0 Optional, about 10 minutes, Jordan's OK first: confirm on the board that the texture unit really can't
      decode them. In a scratch build only, OR bits 10-13 into the compressed-format mask and run the
      `dEQP-VK.texture.compressed.*bc4*|*bc5*` cases through the NPU guard with `PANVK_DEBUG=sync`. Expected: a GPU
      fault or wrong texels (the register is right). If they pass, step 8 shrinks to a quirk; that's unlikely.
- [x] 8.1 Decoded format (R8/RG8 chosen, exact in `test/bc45` and the CTS). R8/RG8 UNORM/SNORM costs 2x the BC size, R16/RG16 4x. panfrost's own table pairs BC4 with
      R16_UNORM (the interchange format Valhall decodes to). Start with R8/RG8, and move to R16 only if the
      `texture.compressed` precision checks fail.
- [ ] 8.2 **1 CTS Fail, see the 2026-12-31 log.** Format support (`get_image_plane_format_features()`, `panvk_physical_device.c:898`). Report BC4/BC5
      UNORM/SNORM as SAMPLED_IMAGE, SAMPLED_IMAGE_FILTER_LINEAR, TRANSFER_SRC/DST and BLIT_SRC, optimal tiling only.
      No STORAGE, no attachments, no HOST_IMAGE_TRANSFER: line 957 adds that to any format with features, and
      `hostImageCopy = true` (`panvk_vX_physical_device.c:498`). Image format properties must agree.
      `textureCompressionBC` (`has_texture_compression_bc()`, vX:311) stays false because it needs BC6H/BC7 too;
      Vulkan allows per-format BC support without it.
- [x] 8.3 Image (`panvk_image.h`: `planes[PANVK_MAX_PLANES]` = 3, `plane_count`, `struct panvk_image_plane`). Add the
      decoded plane and include it in memory requirements, binding and aliasing rules. The raw plane keeps the block
      layout (a BC4 block is 8 bytes like R32G32_UINT, a BC5 block 16 bytes like R32G32B32A32_UINT), so copies and
      block-texel views stay exact.
- [x] 8.4 Views and descriptors (`panvk_vX_image_view.c`). A view in a BC4/BC5 format samples the decoded plane. A
      size-compatible uncompressed view (`BLOCK_TEXEL_VIEW_COMPATIBLE`, e.g. R32G32_UINT) uses the raw plane.
- [x] 8.5 Decode job: a compute shader built with nir_builder, like `vk_texcompress_etc2.c`, run through vk_meta. It
      reads the raw plane and writes the decoded plane for the copied region, block-aligned, for every layer and mip
      level touched. It runs after every write into the image: `CmdCopyMemoryToImageKHR` (buffer-to-image) and
      `CmdCopyImage2` into a BC image (`panvk_vX_cmd_meta.c:502`, `:704`), and any other path that writes it. First
      check which R8/RG8 (or R16) formats v7 can store to; if none can, decode with a draw into the decoded plane
      as a colour attachment instead.
- [x] 8.6 Reads: image-to-buffer (`CmdCopyImageToMemoryKHR`, `:547`) and image-to-image copies *from* a BC image read
      the raw plane, so a round trip is exact. Blits from a BC image sample the decoded plane.
- [x] 8.7 Ordering: the decode belongs to the copy command, before the app's next barrier, so the app's barrier
      after its copy also covers the decode's writes. Check the batch and job order on JM.
- [x] 8.8 Opt-in switch like `PANVK_G52_GEOMETRY` (e.g. `PANVK_G52_BC45=1`), or always on: Jordan's call.
- [x] 8.9 Board tests (Claude writes them, `panvk13/test/bc45/`). Known blocks in both BC4 modes (red0 > red1 gives
      8 values; red0 <= red1 gives 6 values plus 0 and 1, or -1 and 1 for SNORM), SNORM -128 and -127, partial
      blocks at sizes that aren't multiples of 4 (Astroneer has 172x1628), mips, array layers, copy round trips, and
      BC <-> R32G32_UINT image-to-image copies. References: lavapipe (has BC) and Mesa's CPU decoder
      (`src/util/format/u_format_rgtc.c`).
- [ ] 8.10 (run 2026-12-31: all pass except the 8.2 Fail) CTS: `dEQP-VK.texture.compressed.*bc4*|*bc5*`, `dEQP-VK.pipeline.*sampler*format.bc4*|*bc5*`,
      `dEQP-VK.api.copy_and_blit.*bc4*|*bc5*`, `dEQP-VK.image.texel_view_compatible.*bc4*|*bc5*` and
      `dEQP-VK.api.info.*format_properties*bc4*|*bc5*`, then `vk-cts/gs-check.sh TAG` (5935 baseline, 0 changes).
- [ ] 8.11 In the game. The probe layer chooses "native" by itself for any format the driver supports, so only
      BC6H/BC7 would still stand in. Astroneer run: 4 stand-ins instead of 70, normal maps visible, and GPU memory
      compared with run 9 (1.57 GB resident, panfrost fdinfo `drm-resident-memory`).

**Cost to watch: memory.** Raw plus decoded is 3x the BC size with R8/RG8 (5x with R16), and run 9 showed Astroneer is
already memory-bound on this board. If that hurts, a later option is to transcode BC4/BC5 into EAC R11/RG11, which the
G52 has natively at the same size as BC4/BC5, so raw plus EAC is 2x. That's lossy, so check the CTS thresholds.

**Upstream angle.** A shared `vk_texcompress_rgtc` helper in `src/vulkan/runtime`, next to the ETC2 and ASTC ones,
would serve any driver whose hardware lacks BC4/BC5. That's shared Mesa code, so Jordan writes it too.

## Step 9: BC6H/BC7 textures (added 2027-01-01)

Jordan, 2027-01-01: "make a step 9 to add support for BC6/BC7". Same rules as steps 1-8: Jordan writes all of
`src/panfrost` (and any shared `src/util` or `src/vulkan` code), Claude gives locations, reviews, builds, writes tests
outside Mesa and runs the CTS. Line numbers: `158391293ccc` plus the uncommitted step 8 diff.

**Why.** Three reasons:
- Astroneer run 8 created 3 BC6H and 1 BC7 texture. The probe layer still stands in for them with flat blocks.
- Most newer D3D11 games keep nearly all colour textures in BC7 and HDR ones in BC6H, so it matters beyond Astroneer.
- With BC1-BC7 all there, panvk can report `textureCompressionBC` = true (with the switch on). The probe layer then no
  longer has to fake that feature for DXVK. About 1500 CTS cases that step 8 could not run, because they check only
  that feature, would run: 3D textures, pipeline sampler formats and transcoding.

**What the hardware has.** `TEXTURE_FEATURES_0` = `0xf7fe03fe` (read 2026-12-29). Bits 14 (BC6H UF16), 15 (BC6H SF16) and
16 (BC7 UNORM) are clear (`src/panfrost/genxml/v7.xml:96-98`). panvk maps them (`src/panfrost/lib/pan_format.c:257-260`:
`BPTC_RGB_FLOAT`/`BPTC_RGB_UFLOAT` -> BC6H SF16/UF16 with RGBA16F, `BPTC_RGBA_UNORM`/`BPTC_SRGBA` -> BC7 with RGBA8),
but `format_is_supported()` hides them, as it hid BC4/BC5. So this is emulation again.

**Proposed design** (Jordan decides). Build on step 8. Keep its structure (a raw plane with the blocks, a linear decoded
plane, a decode after every write through the same hooks in `CmdCopyMemoryToImageKHR` and `CmdCopyImage2`), and widen
its `panvk_bc45_*` helpers to cover BC6H and BC7.

- **Decoded formats.**
  - BC7 UNORM and SRGB -> R8G8B8A8_UNORM / _SRGB: 4 bytes per texel, raw plus decoded = 5x the BC size. UNORM and SRGB
    decode to the same bytes (sRGB only changes how sampling reads them), so a mutable BC7 image needs no third plane.
    Only the view format differs. That's unlike BC4/BC5, where UNORM and SNORM decode differently.
  - BC6H UFLOAT and SFLOAT -> R16G16B16A16_SFLOAT with alpha 1.0: 8 bytes per texel, 9x. UFLOAT and SFLOAT decode
    differently, so mutable images keep step 8's third-plane rule (17x; DXVK's typeless BC6H may create these).
    B10G11R11_UFLOAT would halve UFLOAT's cost but is lossy (6/6/5-bit mantissas against 10), so try it only if memory
    hurts, and check the CTS thresholds.
- **Decoder: an OpenCL C kernel, not nir_builder.** BC7 has 8 modes, 1 to 3 subsets, 64-entry partition tables, anchor
  indices, p-bits, rotation and index-selection bits. BC6H has 14 modes, delta-coded endpoints, sign extension and
  unquantizing. Written with nir_builder as in step 8, that's very long. Instead, write one kernel file in
  `src/panfrost/libpan/` (next to `libpan_copy.cl`, `tessellator.cl`), built by mesa_clc and dispatched through panvk's
  precompiled-kernel path: `panvk_vX_precomp_cache.c`, `jm/panvk_vX_cmd_precomp.c`; `jm/panvk_vX_cmd_query.c:236` is a
  small example of a call.
  - Port the decode half of Mesa's CPU decoder, `src/util/format/texcompress_bptc_tmp.h` (Intel 2014, MIT): the mode
    tables, `partition_table1/2` at :246/:269, `anchor_indices` at :289, `decompress_rgba_unorm_block` at :657 and the
    float decode after it. The encoder starts at :1527 and isn't needed. Keep its copyright notice in the port.
    Reserved modes decode to zero (the `reserved` entries at :197-:237 and :557, :679, :980).
  - Step 8 forces emulated images to linear, so the kernel can use plain addresses: raw plane base plus row and layer
    strides in, decoded plane base plus strides out. It needs no image descriptors. One thread per 4x4 block writes up
    to 16 texels and skips those past the region's edge.
  - Lesson from step 4: precompiled kernels have no GPU model, so v7 gets BIFROST_LIMITED_CLPER. Use no subgroup ops.
  - Optional later: move step 8's BC4/BC5 decode into the same kernel file, so all emulated BC uses one path.
- **`textureCompressionBC`.** `has_texture_compression_bc()` (`panvk_vX_physical_device.c:309`) needs all ten
  MALI_BC* bits. With the switch on and BC4-BC7 emulated, it can report true. The feature then promises
  SAMPLED_IMAGE, BLIT_SRC and SAMPLED_IMAGE_FILTER_LINEAR in optimal tiling for all 16 BC formats (BC1 RGB/RGBA and
  every sRGB variant included); check that the hardware BC1-BC3 entries already report those.
- **Host image transfer (step 8's open 8.2).** The same CTS rule applies: every sampled format needs
  HOST_IMAGE_TRANSFER while `hostImageCopy` is on. The mustpass has 1254 `image.host_image_copy` cases for BC6H/BC7.
  Solve it once for all emulated BC formats: the host copy writes the raw plane and decodes on the CPU into the linear
  decoded plane(s), with `util_format_bptc_*` and `util_format_rgtc*` (`src/util/format/u_format_bptc.c`,
  `u_format_rgtc.c`).

- [ ] 9.0 Prerequisite: step 8 committed, and Jordan's decision on 8.2 (it is shared with 9.7).
- [ ] 9.1 Decoded formats and plane count: BC7 -> RGBA8 with 2 planes (UNORM/SRGB share the decoded plane); BC6H ->
      RGBA16F with 2 planes, 3 for mutable images that may be viewed as the other float kind.
- [ ] 9.2 Format support: widen `panvk_format_needs_bc45_emulation()` and the emulated branch of
      `get_image_plane_format_features()` (`panvk_physical_device.c`) to BC6H/BC7, same features as step 8. Image format
      properties must agree (optimal tiling only).
- [ ] 9.3 Image planes and views: widen step 8's helpers (`panvk_image.h` `panvk_bc45_emulation_format()` and
      `panvk_bc45_alternate_format()`, `panvk_image_view.h`, `select_plane_pfmt()` in `panvk_image.c`,
      `panvk_vX_image_view.c`). An sRGB view of BC7 is the decoded plane viewed as R8G8B8A8_SRGB.
- [ ] 9.4 Decoder kernel (libpan OpenCL C): all 8 BC7 modes and its reserved mode, all 14 BC6H modes in signed and
      unsigned form and its reserved modes. Bit-exact against the CPU decoder it's ported from.
- [ ] 9.5 Dispatch from step 8's hooks (`panvk_vX_cmd_meta.c`, after the compute copy in `CmdCopyMemoryToImageKHR` and
      `CmdCopyImage2`) through the JM precomp path, with barriers as in step 8's `decode_bc45_region()`, then check
      the batch and job order (8.7).
- [ ] 9.6 Report `textureCompressionBC` = true when the switch is on and all of BC4-BC7 are emulated. Report 3D BC
      images only if the 3D cases pass.
- [ ] 9.7 Host image transfer for all emulated BC formats (closes 8.2 too).
- [ ] 9.8 Switch: widen `PANVK_G52_BC45` into one BC switch (e.g. `PANVK_G52_BC=1`) or add `PANVK_G52_BC67=1`. Jordan's
      call. `textureCompressionBC` needs both BC4/BC5 and BC6H/BC7 on.
- [ ] 9.9 Board tests (Claude writes them, `panvk13/test/bc67/`, like `test/bc45`):
      - BC7: every mode, partitions and anchors, p-bits, rotation and index selection (modes 4 and 5), and the
        reserved mode.
      - BC6H: all 14 modes signed and unsigned, delta endpoints that wrap, and the reserved modes.
      - Sizes 4x4, 51x63 and 172x1628, 2 mips and 2 layers, padded strides, exact copy round trips, and BC <->
        R32G32B32A32_UINT copies.
      - Blits to RGBA8 and RGBA16F checked against lavapipe (it has BC) and `util_format_bptc_*_fetch_rgba`: exact
        for BC7, and the same half-float bits for BC6H.
- [ ] 9.10 CTS:
      - New `vk-cts/lists/bc67-step9.txt`: every bc6h|bc7 case of the mustpass, 7450.
      - Re-run `lists/bc45-step8.txt`, where the cases gated on `textureCompressionBC` now run.
      - Then every bc1-bc7 case (27338; BC1-BC3 now also go through the feature-gated paths).
      - `vk-cts/gs-check.sh TAG` with the switch off, and the 5935 baseline with all switches on (as
        `bc45-flagon.sh` does).
- [ ] 9.11 In the game: the probe layer picks "native" for every BC format, so 0 stand-ins. Compare the look and the GPU
      memory with runs 9 and 10.

**Cost to watch: memory.** BC7 costs 5x and BC6H 9x (17x when mutable). Astroneer has only 4 of these textures, so it
won't notice, but a BC7-heavy game would. A later option is transcoding BC7 into ASTC 4x4 LDR and BC6H into ASTC 4x4
HDR: the G52 has both in hardware with the same 16-byte block, so raw plus transcoded = 2x. But encoding ASTC on the
GPU is a big job, and lossy. Parked until memory forces it.

**Upstream angle.** Other Bifrost Malis also lack BC4-BC7. Together with step 8 this would give panvk full BC on them.
A shared `vk_texcompress_bptc` helper in `src/vulkan/runtime` would also fit there, but libpan kernels are panvk-only,
so Jordan picks which.

## Parked ideas (not part of the step plan)

Ideas Jordan chose to keep aside (2026-12-15). Not scheduled; pick one up only after step 7, if at all.

**A compute-only queue family on JM** (asked 2026-12-15). panvk exposes one GRAPHICS|COMPUTE|TRANSFER family on every
generation, so the CTS skips 65 `api.command_buffers.indirect_compute_dispatch_*` cases ("Exclusive compute queue not
supported", seen in the 7a list).
- What it takes (Jordan's code, `src/panfrost`): a new `PANVK_QUEUE_FAMILY_*` value (`panvk_device.h:37`), an entry in
  the family table (`panvk_physical_device.c:612`), and the four `switch`es in `panvk_vX_device.c` (priority check,
  create, destroy, status); the create case can reuse `create_gpu_queue`. A JM queue is just a `vk_queue` + a syncobj.
- Only a separate queue in name: the panfrost uapi has `PANFROST_JD_REQ_FS` and `PANFROST_JD_REQ_CYCLE_COUNT` only, so
  compute jobs share the vertex/tiler slot (JS1), and both queues' jobs go through the same per-file scheduler entity
  in submission order. The only new overlap: one queue's compute against the other's fragment jobs, on the same two
  shader cores.
- Buys: the 65 cases run; apps that use a dedicated compute queue when one exists (e.g. vkd3d-proton) would use it.
  Nothing for the targets: Portal 2 / Half-Life go through DXVK D3D9, and GPU compute work here prefers OpenGL.
- Watch: the family loop stops at the BIND family when sparse binding is off (`panvk_physical_device.c:636`), so put
  the new family before BIND; a compute queue must also take transfer commands (copies, fills, updates), test those
  on it; cross-queue `synchronization.*` CTS cases start running; the poly heap assumes strict batch order, fine as
  long as only the graphics queue draws. JM only, or behind a switch like the others.

## Open questions

| Question | Settled by |
|---|---|
| Does LD_ATTR work from a COMPUTE job on v7? | **yes** (step 1, swvs_test 36/36, 2026-12-12) |
| Is MR 38401 still a draft, and is anyone doing the JM side? | 2026-12-12: head unchanged, `cb3e8636d994` (2025-11-26), fetched as `refs/mr/38401-head`; its GS case does not serialize `gs_info`. Open/draft state and comments: GitLab blocks automated reads, Jordan checks in a browser or on `#panfrost` |
| Split large dynamic draws, or limit them? | step 3 |
| Is 4d easier after step 5? | before starting 4d |
| Does a heavy GS hit the 500 ms job limit (problem 7)? | step 3, `basic.output_128` and the `emit` group |
| Does Astroneer create hull/domain shaders, and which BC formats does it use? | BC: **59 BC5, 7 BC4, 3 BC6H, 1 BC7** (run 8, 2026-12-26), hence step 8. Hull/domain: none up to the main menu (runs 8-9, 0 tess pipelines); in-game not seen yet |

## Log (newest last)

- 2026-12-08: steps 0a and 0b committed. 32-bit driver `git-7db7eb1717` built and tested under FEX: layer test correct, 0 GPU faults.
- 2026-12-08: file created. Portal 2 set to the new driver with the layer workaround off; run started 22:06.
- 2026-12-08 22:12-22:22: **Portal 2 in-game hang fixed by step 0.** `sp_a1_intro2` with the workaround off ("cut to 1 layer=0"): more than
  1000 frames, the 16384x16384 256-layer pass in 159 of the 643 submits still in the log, 0 failed submits, 0 GPU faults in the kernel log.
  About 4 FPS with `PANVK_DEBUG=sync`, 4x MSAA and maximum settings (the game had re-detected them). The submits containing that pass
  take 72% of the time (median 189 ms, max 750 ms); they also hold the main scene, so how much is the pass itself is not measured.
  Natively the pass alone takes about 48 ms.
- 2026-12-09: step 0 installed everywhere: system arm64 (root step 309, run by Jordan, check.sh ALL PASS) and both Steam copies
  (i386 + x86_64, `x86-mesa-panvk/README.md`). Release builds: `panvk13/build-step0-release.sh`.
- 2026-12-09: step 1.1 (link poly) + 1.2 (SW variant enum, two v7 sysval addresses) uncommitted: 0 of 5935 results changed
  (`vk-cts/results/gs-step1-2.log`), layer test correct, 0 GPU faults.
- 2026-12-09: step 1.1 + 1.2 committed by Jordan as 2a20161a7597. Step 1.3 part 1 (`panvk_lower_nir()` once on `info->nir`
  before the VS variant loop; on v7 a second call would leak `desc_info.others.map`): 0 of 5935 changed, layer test
  correct, 0 GPU faults (`vk-cts/results/gs-step1-3a.log`).
- 2026-12-11: step 1.3 (SW lowering, uncommitted) + compile half of `PANVK_DEBUG=sw_vs`: flag off 0 of 5935 changed, layer
  test correct, 0 GPU faults (`vk-cts/results/gs-step1-3.log`). Flag on, `nullrp_test`: the HW variant compiles, the SW
  lowering passes NIR validation, then Bifrost postprocess aborts in `nir_divergence_analysis` (`bifrost_nir.c:992`) on
  `load_vertex_param_buffer_poly`: it is lowered later by `panvk_lower_sysvals`. Fix: add it to the uniform list next to
  `load_ro_sink_address_poly` (`nir_divergence_analysis.c:404`). Dump: `vk-cts/results/gs-step1-3-swvs-compile.txt`.
- 2026-12-12: with the divergence line (`nir_divergence_analysis.c`, uncommitted), `PANVK_DEBUG=sw_vs nullrp_test` compiles
  the SW variant of `quad6.vert` as a 1x1x1 COMPUTE shader: global ID preload, index fetch for u8/u16/u32 behind
  `index_size != 0`, + `first_vertex` (push constant), linear ID = y * input vertices + x, address = output buffer +
  linear ID * 16 (only POS written), four scalar `store_global` of (+-0.5, +-0.5, 0.5, 1.0). HW draws still correct
  (262656 samples). Nothing launched yet (1.5). Build frozen in `mesa-panvk-gs/install-step1-3b`, dump
  `vk-cts/results/gs-step1-3b-swvs-compile.txt`.
- 2026-12-12: step 1.4 (uncommitted: `bifrost_compile.c:1500` assert allows COMPUTE, `struct panvk_sw_vs_attrib_rates`,
  `lower_sw_vs_input_intr`). Build 0 warnings. `PANVK_DEBUG=sw_vs swvs_test`: exit 3 as expected (not launched), no
  asserts; the COMPUTE variant has one `LD_ATTR_IMM` per input (attribute 0-3, instance `#0`; `a_f` f32.v3, `a_un` f32.v4,
  `a_s16`/`a_inst` auto), the rate mask loaded once, `divisor[i]` at table + 4 + 4i, exact `nir_lower_idiv` sequence,
  `divisor == 0 -> 0` and the per-instance `bcsel`. Dump `vk-cts/results/gs-step1-4a-swvs-compile.txt`, build
  `install-step1-4a`. Flag off (`gs-check.sh step1-4`): 0 of 5935 changed, layer test PASS 1/4/16 direct + indirect,
  0 GPU faults (`vk-cts/results/gs-step1-4.log`). Next: 1.5 (draw side).
- 2026-12-12: 1.4 committed by Jordan (`pan/bi` assert b785129ba47c, input lowering 85fcc664a25e; hook moved to the top,
  853d1fac3984, tree unchanged). Step 1.5 (draw side, uncommitted: `panvk_shader_sw_variant`, `panvk_draw_data.sw`,
  `panvk_draw_prepare_sw_attribs`, `panvk_draw_prepare_sw_vs_job`, job-count +1) + 1.6 launch half (call sites in
  `panvk_cmd_draw` and `panvk_cmd_draw_indirect`): build 0 warnings. **`PANVK_DEBUG=sw_vs,sync MESA_SHADER_CACHE_DISABLE=true
  swvs_test`: 36/36 PASS, 0 GPU faults** (`vk-cts/results/gs-step1-5a-swvs.txt`, build `install-step1-5a`). Flag off
  (`gs-check.sh step1-5`, same source): 0 of 5935 changed, layer test PASS, 0 GPU faults. **Step 1 done.** Open: add
  `!cmdbuf->state.gfx.vk_meta` to the hook condition; the invocation-bits guard silently skips draws needing > 31 bits
  (step 3, split large draws). Next: step 2.
- 2026-12-12: step 1 committed by Jordan: 1.5 `6eed187996fc` "panvk: Emit a software vertex shader job on JM", hook (now
  with launch half, `vk_meta` guard) `10e4f129bac6` on top. Review fixes in: TODO on the invocation-bits guard,
  `assert(sw)`. Committed tree rebuilt (0 warnings) and re-run: `swvs_test` 36/36, 0 GPU faults
  (`vk-cts/results/gs-step1-5b-swvs.txt`, build `install-step1-5b`). Flag-off code unchanged from `gs-check step1-5`.
  Not pushed.
- 2026-12-12: Jordan reworded the last two commits: 1.5 is now `22c2e04485e8`, hook `0213ca4a5c59`; tree identical to
  the tested `10e4f129bac6`. Handoff for steps 2-6 written: `GEOMETRY-HANDOFF.md` (step 2 line numbers refreshed there).
- 2026-12-12: step 2 started. MR 38401 head unchanged (`cb3e8636d994`, 2025-11-26), fetched as `refs/mr/38401-head`.
  Jordan wrote 2a (uncommitted: GS case in `panvk_compile_shader`, RAST/MAIN variants, `gs_info` serialize, sysvals
  `poly_geometry_params_addr` + `provoking_last`, `pan_nir_lower_vertex_id` on `rast`, `PANVK_DEBUG=gs`) and committed the
  divergence line as `b822256c0a77` (trailer reads `Generated-by: LLM`; flagged, Jordan to fix). Test `panvk13/test/gs`
  written (12 cases, lavapipe references in `ref/`). Build `install-step2a-a`, 0 warnings: `--compile` with the flag: all
  11 GS pipelines compile, cache round trip is a hit (15792 bytes); `main` is empty for static shapes; `plain` on the Mali is
  pixel-identical to lavapipe. With the flag, any pipeline bind asserts at `shader.c:2732` until 2b.
  Flag off (`gs-check.sh step2a`, same source): 0 of 5935 changed, layer test PASS 1/4/16 direct + indirect, 0 GPU faults
  (`vk-cts/results/gs-step2a.log`). Next: 2b.
- 2026-12-12: 2a committed by Jordan (20:38, not pushed): `443ff2e134b4` nir/divergence param buffer (trailer now
  `Assisted-by: LLM`), `51005083f73f` nir/divergence `load_provoking_last`, `326388f8d981` "panvk: Compile geometry shader
  variants on v7"; hook rewritten as `3822a7c85eaa` "panvk: Add local sw_vs and gs debug hooks" (sw_vs code unchanged per
  range-diff, + `PANVK_DEBUG=gs`), still on top. Tip tree identical to the tested one (`gs-step2a.diff`). `326388f8d981`
  without the hook: no hook-only names, its 4 changed .c files compile for v6-v14 (17 objects, 0 warnings, out-of-tree).
- 2026-12-12: 2b written by Jordan (uncommitted, 8 files +96/-4: `state.gfx.gs`, `GS`/`GS_PUSH_UNIFORMS` dirty bits, bind
  GEOMETRY incl. NULL, push-constant bit, GS in `used_set_mask` (both places), GS desc tables + dyn SSBOs in JM
  `prepare_draw`, GS push uniforms (`main` variant) in `prepare_draw_layer`, meta save/clear/restore). `gs-check step2b`
  (built by Jordan 23:05, ninja up to date, 35 objects syntax-checked v6-v14: 0 warnings): 0 of 5935 changed, layer test
  PASS 1/4/16 direct + indirect, 0 GPU faults. With `PANVK_DEBUG=gs`: bind assert gone, `plain` PASS exact 4096/4096,
  `--compile` 12/12, cache hit; 0 faults. GS draws not run on the GPU yet (VS output would not match the FS layout until
  2c/2d). Review items (push uniforms every draw, GS copy-desc job, GS dyn SSBOs, link rast with FS) listed under 2b.
- 2026-12-13: Jordan reworded the 2a messages (`97d0089514d6` "nir/divergence: Handle load_provoking_last", `56eeae7cbb13`
  + sysvals sentence; hook now `fe6992974257`; trees identical per range-diff). 2b review fix: GS push uniforms built on
  every draw (`if (gs)`), helper renamed `panvk_shader_gs_main_variant`. `gs-check step2b-a` (245 objects rebuilt,
  0 warnings): 0 of 5935 changed, layer test 18/18 PASS, 0 GPU faults. Flag on: `--compile` 12/12, cache hit, `plain` PASS
  exact 4096/4096, 0 faults. Tree = tested diff (`gs-step2b-a.diff`). 2b still uncommitted (goes in with 2c). Next: 2c.
- 2026-12-13: 2c written by Jordan (uncommitted, on top of 2b-a: +60/-31 in `jm/panvk_vX_cmd_draw.c`, `panvk_cmd_draw.h`,
  `panvk_shader.h`): `panvk_shader_last_vertex_variant`, `panvk_get_raster_prim` (= `gs_info.mode`, decomposed for
  `STATIC_PER_INSTANCE`, strip for `STATIC_PER_PRIM`), 11 call sites, GS desc tables in the vertex DCD, relink on GS dirty.
  Syntax check 28 objects v6-v14: 0 warnings. Review: `prepare_draw_layer` still uses the API VS (push uniforms + IDVS
  choice), vertex DCD takes `main`'s push uniforms, FS RSD not dirty on GS; listed under 2c. My tracker row for
  `panvk_emit_vertex_dcd` ("the GS push uniforms") was misleading and is corrected.
- 2026-12-13: 2c review fixed by Jordan (`prepare_draw_layer` uses the last vertex variant, vertex DCD back on
  `vs.push_uniforms`, FS RSD dirty on GS, indent, `raster_prim` local). `gs-check step2c` (2b + 2c, built by Jordan
  03:23, ninja up to date; JM draw syntax-checked v6/v7: 0 warnings): 0 of 5935 changed, layer test 18/18 PASS, 0 GPU
  faults. Flag on: `--compile` 12/12, cache hit, `plain` PASS exact 4096/4096, 0 faults. Tree = tested diff
  (`gs-step2c.diff`). Ready to commit (2b + 2c, hook back on top). Next: 2d.
- 2026-12-13: Jordan asked for tessellation as step 7, after the GS steps. Added the step 7 section and status row. Found
  while scoping: DXVK's feature level 11_0 also needs `multiDrawIndirect`, which is false on v7 because JM asserts
  `drawCount == 1`. That became 7a, which is small and independent. Astroneer (UE4) also needs BC4-BC7, which this G52
  lacks; that is outside this plan.
- 2026-12-13: 2b + 2c committed by Jordan as `e6e9ef52406d` "panvk: Bind and rasterize geometry shaders on v7" (not
  pushed); hook moved back on top as `37ede032e786` (identical per range-diff). Tip tree = tested `gs-step2c.diff`.
  `e6e9ef52406d` without the hook: no hook-only names, its 4 hook-touched .c files compile v6-v14 (17 objects, 0
  warnings). Message nit: "metadata state" means the vk_meta save/restore. Next: 2d.
- 2026-12-13: 2d written by Jordan (uncommitted, jm draw +271/-19: GS params, SW VS output buffer, GS copy-desc job,
  `main` job for dynamic shapes, job chain). Syntax check v6/v7: 0 warnings. Not run on the GPU: review found the input
  topology taken from the raster prim and `vertex_range`/`padded_vertex_count` left at the API counts; list under 2d.
- 2026-12-13: 2d second version (uncommitted): all review items fixed, dynamic pieces removed (indexed shapes and
  indirect draws with a GS are skipped). Frozen `install-step2d-a` (built by Jordan 05:30, ninja up to date; JM draw 0
  warnings). GPU, flag on, one case at a time: PASS `quad`, `points`, `cache`, `plain_then_gs`, `plain` (all exact);
  `pass`, `wire`, `two`, `strip`, `inst`, `primid` draw nothing and `gs_then_plain` misses its GS half; 0 GPU faults.
  Cause: poly makes every triangle-input GS `DYNAMIC_INDEXED` (see the finding under 2d), so 2d skips them as designed.
  Step 2's static scope = point-input GS (all of those PASS); the triangle cases are step 3. gs_test labels corrected.
- 2026-12-13: 2d committed by Jordan as `4e90a001451d` "panvk: Launch static geometry shaders on v7" (not pushed);
  hook back on top as `bfb90e77ebe0` (now an `else` branch after the GS block; indirect hook unchanged). All cleanup items
  done. `4e90a001451d` without the hook: no hook names, the 4 hook-touched .c files compile v6-v14 (17 objects, 0
  warnings). `gs-check step2d` (tip, flag off; driver already current, built 06:29): layer test 18/18, 0 of 5935
  changed, 0 GPU faults. Flag on (`install-step2d`), one case at a time: PASS exact `plain`, `quad`, `points`, `cache`,
  `plain_then_gs`; the 7 triangle-input cases draw nothing as expected (dynamic shape, skipped); `--compile` 12/12,
  cache round trip OK; 0 GPU faults. Step 2's static scope is done; step 3 next.
- 2026-12-13: Jordan amended the whitespace nits: 2d is now `11352f12cd0e` (same message), hook `570a697c3c9f` (message
  updated). With whitespace stripped, both versions of `panvk_vX_cmd_draw.c` are byte-identical to the tested
  `4e90a001451d`/`bfb90e77ebe0`, so the `gs-check step2d` and `install-step2d` results stand. Step 2 boxes ticked; GS
  dynamic SSBOs and the 7 triangle-input cases moved to step 3, the optional VS push-uniform item marked skipped.
  Step 2 done.
- 2026-12-13: step 3 first version from Jordan (uncommitted, 10 files, +311/-211; tested as `vk-cts/results/gs-step3.diff`).
  `gs-check step3`: 0 of 5935 changed, layer 18/18, 0 faults; 33 objects compiled for every arch, 0 warnings.
  `PANVK_DEBUG=gs`: `test/gs` 12/12 exact (triangle-input cases now draw); geometry CTS list 84 Pass, 10 NotSupported,
  0 failures, 0 faults. Review list under step 3 (indirect IDVS dependency, limits to the hook, `sw_job.gpu` assert).
- 2026-12-13: step 3 review fixes (uncommitted; only jm draw changed since `gs-step3.diff`): `assert(sw_job.gpu)`, and the
  indirect IDVS job now waits on the helper as `local_dep` with `suppress_prefetch`. Compiled v6/v7, 0 warnings.
  `gs-check step3a`: 0 of 5935 changed, layer 18/18, 0 faults. `PANVK_DEBUG=gs`: `test/gs` 12/12 exact; geometry list
  84 Pass + 10 NotSupported, identical to the first version (`results/gs-step3a-cts/`), 0 faults. Ready to commit;
  the limits go into the hook.
- 2026-12-13: step 3 committed by Jordan (not pushed), reordered so the hook is on top again: `c6e4aceb2892` panvk: Fix
  IDVS job dependencies (Fixes: 743b41a28446, a382e97339a3); `64a2b1b1561b` poly: Track geometry shader vertex ID stride;
  `51ad9b0ea61e` panvk: Support geometry shader dynamic SSBOs; `0c0477fbfacd` panvk: Discard unlinked geometry PrimitiveID
  outputs; `118c46b8b0f9` panvk: Launch indexed geometry shader draws on JM; hook `fdeae4d37a4a` (limits squashed in).
  Tip tree = tested `gs-step3a.diff`. Order checked first by an in-memory replay (`merge-tree`, no conflicts); every
  commit is tree-identical to that replay, and each step 3 commit compiles without the hook (2/10/25/9/34 objects, 0
  warnings; overlay proven by a negative test). All have `Assisted-by: LLM` and bodies. Message nits for before
  upstream: `51ad9b0ea61e` says "dynamically indexed SSBOs" (it is dynamic storage buffers, the dynamic-offset type);
  `118c46b8b0f9` "rather than splitting them, preserving gl_PrimitiveIDIn" reads as if refusing preserves it.
  Step 3 done; step 4 next.
- 2026-12-13: Jordan reworded two step 3 messages (trees unchanged, other messages unchanged): dynamic SSBOs is now
  `0ced98c36451` ("dynamic storage buffer descriptors (the Vulkan dynamic-offset descriptor type)"), the JM launch is
  `3f77506fc253` ("Splitting such draws would require additional care to preserve gl_PrimitiveIDIn"); rebased on top:
  PrimitiveID `756288d2f443`, hook `eb624e2ab2a6`. Nit for before upstream: 3 lines in `0ced98c36451`/`3f77506fc253`
  are 76 characters, Mesa's limit is 75 (`docs/submittingpatches.rst:129`).
- 2026-12-13: Jordan fixed the 76-character lines (trees unchanged; all message lines now <= 75): dynamic SSBOs
  `ee2d5b223b8c`, PrimitiveID `d8b16e1dc245`, JM launch `3d28ac946830`, hook `7d7d2d34a33d`. The long lines were split,
  not re-wrapped, so three paragraphs have a stranded fragment ("GS table", "additional", "supplies a"; also "order.").
- 2026-12-13: Jordan re-flowed the messages (trees and wording unchanged, max line 74, `Assisted-by: LLM` on all six):
  dynamic SSBOs `e3df6ec83b01`, PrimitiveID `95737430e0af`, JM launch `68ba6f37e93c`, hook `578ecad526c6`. Step 3
  commit messages final.
- 2026-12-13: step 4 survey on the committed step 3 (`install-step3a`, flag on): geometry list 12 Pass / 91 Fail / 1 Crash
  / 2 NotSupported; adjacency-without-GS list 40 Crash (translate_prim) / 304 NotSupported. Findings and plan written
  into the step 4 checklist (4a bcsel per emit, 4b draw-time PrimitiveID select, 4c draw rewrite, 4d after step 5).
- 2026-12-13: Jordan's step 4 (uncommitted on `578ecad526c6`, all of 4a-4d plus a cube preload fix; frozen
  `install-step4`, diff `vk-cts/results/gs-step4.diff`). 4d done without step 5: GPU unroll kernel + job-patch kernels.
  Flag off: `gs-check step4` 0 of 5935 changed, layer test 18/18, 0 faults. 24 changed objects (all arches) and the
  v6/v7 libpan kernels compile with 0 warnings. Flag on: `test/gs` 12/12 exact, `--compile` 12/12; `gs-step4.txt`
  104 Pass / 2 NotSupported (point_size, primitive_id.matching), was 12; `gs-step3.txt` unchanged 84/10;
  `gs-step4-adj.txt` 40 Pass (was 40 Crash). New `lists/gs-step4-extra.txt` (482: input_assembly / basic_draw /
  clipping adjacency, implicit_primitive_id x3 pipeline modes, culling.primitive_id, SPIR-V PrimitiveID names):
  128 Pass / 278 Fail / 76 NotSupported and 597 kernel fault lines (`Unhandled Page fault ... VA 0x40`). All 278
  failures are on the gather path (draw_indexed, draw_indirect, draw_indexed_indirect, input_assembly); every gather
  case faults once, even the ones that pass. Cause: `panlib_gather_adjacency` uses `local` memory (WLS 204 B), but
  `cmd_dispatch_prepare_tls` (`jm/panvk_vX_cmd_dispatch.c`) assigns `wls.size` per dispatch, so the following
  `panlib_draw_indexed_indirect_helper` (WLS 0) resets it and the batch gets no WLS. Fix: subgroup ops instead of
  `local` (one 8-lane subgroup on v7); optional: take the max in `cmd_dispatch_prepare_tls`. `gs_unroll_restart`
  reserves 24 B WLS but only touches it on the multi-subgroup path (never taken), no faults.
- 2026-12-14: Jordan's gather fix (frozen `install-step4a`, diff `vk-cts/results/gs-step4a.diff`): `panlib_gather_adjacency`
  is now `KERNEL(1)`, one thread, no `local`, no cross-lane ops. Subgroup ops were not an option: precompiled kernels
  have no GPU model, so `bifrost_get_quirks` sets `BIFROST_LIMITED_CLPER` on v7, and read_invocation / reduce emit
  CLPER_I32 with subgroup8, which asserts in `bi_pack.c` (asserts are on). Ballot (WMASK) is not affected, so the
  unroll kernel's single-subgroup scan is fine. Decoded v7 kernels: gather WLS 0, local 1 (was 204 B, 8).
  Flag off: `gs-check step4a` 0 of 5935 changed, layer test 18/18, 0 faults, 0 warnings. Flag on (log
  `results/gs-step4a-flagon.log`): `gs-step4-extra` 406 Pass / 76 NotSupported (was 128 / 278 Fail), `gs-step4`
  104/2, `gs-step3` 84/10, `gs-step4-adj` 40/304, `test/gs` 12/12 exact + `--compile`; 0 GPU faults in every run.
  Open nits (optional): stale `gs_jobs` comment (`jm/panvk_vX_cmd_draw.c`), `arch == 7` vs `arch < 9`
  (`pan_nir_collect_varyings.c`). Known limit: the one-thread gather walks the whole index list, not measured on
  big draws. Next: Jordan commits, then check the commits against `gs-step4a.diff`. Suggested split (hook stays on
  top): cube preload fix; 4a; pan/compiler PrimitiveID generic on v7; 4b; 4c (`u_reduced_prim`, helpers, CPU path,
  gather kernel); poly `poly_unroll_geometry_into` split; 4d; optional `cmd_dispatch_prepare_tls` max-WLS fix.
- 2026-12-14: Jordan committed step 4 as 8 commits `1f7bc19eb32f..4d0046c0a21f` ON TOP of the hook `578ecad526c6`.
  Tip tree `72517650` = tested `gs-step4a.diff` plus both nits (`arch < 9`; `gs_jobs` comment), no v7 change.
  Problems: (1) hook is below step 4, must be on top; (2) `ec1dd6fe3722 panvk: Handle adjacency draws on v7` does
  not build alone: it calls `without_adjacency()`, which `495c016e9f64 panvk: Add adjacency topology mapping` adds
  later (v6+v7: implicit declaration, error); (3) every message is subject-only and ends with
  `Co-authored-by: Copilot <...>` instead of `Assisted-by: LLM`. Replayed in a scratch repo (todo: picks in order,
  `fixup 495c016e9f64` right after `ec1dd6fe3722`, hook last): no conflicts, final tree identical (`72517650`), every
  step 4 commit compiles alone (C objects all arches + libpan v6/v7 + libpoly CL), 0 warnings. Style (not
  CI-enforced for src/panfrost, `.clang-format` says 80): 30 added lines over 80 columns, 16 in `draw_helper.cl`,
  14 in `jm/panvk_vX_cmd_draw.c`. Next: Jordan rebases (fixup + reorder + reword), then check again.
- 2026-12-14, Jordan's rebase: now 7 commits `f445e7c0132a..e86c0b537c49`, bodies added (all lines <= 70), tree
  still `72517650`. Still wrong: (1) the fixup went into the POLY commit (`c9a0ba0349b2` now also adds
  `without_adjacency` to `jm/panvk_vX_cmd_draw.c`), so `34edb71114fb panvk: Handle adjacency draws on v7` still does
  not build alone (same patch as `ec1dd6fe3722`); (2) hook still under step 4; (3) every message has both
  `Generated-by: LLM` and `Assisted-by: LLM` (Mesa: one or the other). Fix written to
  `panvk13/step4-rebase-todo.txt` (no editor stops: moves the 12-line hunk into the adjacency commit with
  `git apply` + amend, drops `Generated-by: LLM`, hook last). Tested in a scratch repo: clean, final tree
  `72517650`, all 8 per-commit trees identical to the series compiled earlier (each builds alone, 0 warnings).
- 2026-12-14: Jordan ran `step4-rebase-todo.txt`. Final series on `68ba6f37e93c`: `c74413e32c79`, `57fc60695f91`,
  `ce3240e8ee51`, `d4d65fd49c2b`, `c19174c21a20`, `d0cb5fea6d3c`, `895082484242`, hook `f92cdd206996` on top. All 8
  trees identical to the series compiled commit by commit (each builds alone, 0 warnings); tip tree `72517650` = tested
  `gs-step4a.diff` + the two nits. Messages: bodies, <= 70 columns, `Assisted-by: LLM` only (Copilot co-author line
  kept, Jordan's call). STEP 4 DONE; nothing pushed. Optional leftover: 30 added lines over 80 columns.
- 2026-12-14: Step 4 boxes ticked (all items covered by the committed series and its tests). Jordan wrote step 5
  (uncommitted, 3 files +343/-62; diff `vk-cts/results/gs-step5.diff`). Claude added `test/gs --indirect` and 15 cases
  (`idx`, `idx_quad`, `tri`, `restart`, `restart32`, `zero_count`, `zero_inst`, `zero_idx`, `zero_idx_nogs`,
  `gpu_cmd`, `layered`, `many` (2000 draws), `heap`, `heap_pts`, `heap_tri`; new `layer.geom`, `tri.geom`; lavapipe
  passes all in both modes). `gs-check step5`: 0 of 5935 changed, 0 faults; 4 objects recompiled alone, 0 warnings.
  Flag on (`gs-step5-flagon.log`): `test/gs` 24/24 in `gs,sync`, `gs`, each direct and `--indirect`; `--compile` rc 0;
  `swvs_test` 36/36; gs-step3 84/10, gs-step4 104/2, gs-step4-extra 406/76, gs-step4-adj 40/304 (= step 4a), 0 faults.
  Then two cases added after that run: `heap_tri` loses the device (5b estimate, see 5b), and `zero_idx_nogs` (no GS,
  16-bit `indexCount` 0, indexed indirect) crashes `install-base` and `install-step4a` (`FATAL: GPU heap overflow,
  allocating size 4293918752`: min/max stay at 0xffff/0, range wraps) but passes on step5: Jordan's
  `vertex.count == 0` in `panlib_patch_draw` fixes an UPSTREAM JM bug (line from the upstream root) -> separate commit.
  Correction: JM secondaries are replayed into the primary (`vk_cmd_enqueue`), so the heap reset covers them.
- 2026-12-14: Jordan fixed the estimate and committed step 5 on `895082484242`: `d87db32adac0 panfrost: Skip empty
  indexed indirect draws on JM`, `ba6d16f7e4ec panvk: Apply SW VS base instance in the shader`, `a93cef1abd0a panvk:
  Factor GS compute job submission` (exact move, same job order/deps/flags), `09f642c419d1 panvk: Support geometry
  shaders for indirect draws on JM`, hook `6094f948a61b` on top (now also holds the `!draw->gs.active` / `NULL` bits
  of its SW_VS blocks). Committed tree = tested `gs-step5.diff` + the ALIGN_POT fix + comment merge + line wrapping.
  Each commit compiles alone (JM draw v6/v7, shader v6/v7/v10, libpan CL v6/v7/v10), 0 warnings. `gs-check step5a`:
  0 of 5935 changed, 0 faults. Flag on (`gs-step5a-flagon.log`): `test/gs` 27/27 in all four modes (incl. `heap_tri`,
  `zero_idx_nogs`), `--compile` rc 0, `swvs_test` 36/36, gs-step3 84/10, gs-step4 104/2, extra 406/76, adj 40/304,
  0 faults. STEP 5 DONE; nothing pushed. Message leftovers (Jordan's call): 77-column body lines in `d87db32adac0`
  and `ba6d16f7e4ec` (limit 75); trailers are `Generated-by: LLM` (step 4 used `Assisted-by`); the hook has a stray
  `Assisted-by: LLM` paragraph above its `Generated-by` trailer. Step 6 (opt-in switch) is next.
- 2026-12-14: Jordan reworded step 5 (trees identical, checked): `d7ce2a09aa65`, `242949d8a8fc`, `b8118794e38f`,
  `0a3b5d782e3a`, hook `893cf8b7a706`. 77-column lines rewrapped; trailers now `Assisted-by: LLM`. Tested results stand.
- 2026-12-14 evening: step 6 + 7a written by Jordan (uncommitted, on top of hook `893cf8b7a706`): `PANVK_G52_GEOMETRY`
  (DEBUG_GET_ONCE_BOOL_OPTION, v7 only, off by default) gates `geometryShader` + the GS limits; `sw_vs`/`gs` debug
  flags and the plain-draw SW VS path removed (hook content fully gone, no leftover references); 7a: CPU loop
  `panvk_cmd_draw_indirect_array` (stride, draw_count 1 per draw), v7 `draw_id` sysval for gl_DrawID (kept through
  the GS params rebuild, set before the SW VS push uniforms), `multiDrawIndirect` + `maxDrawIndirectCount` UINT32_MAX
  on v7 NOT behind the switch. Claude's review: logic correct; changed objects compile v6/v7/v10, 0 warnings; one
  82-column line (`poly_vertex_params_addr = draw->gs.vertex_params.gpu`). Working tree also deletes AGENTS.md,
  CLAUDE.md, GEMINI.md (flagged to Jordan, not Claude's doing). Tests: `test/gs` +6 mdi cases (drawid.vert tints by
  gl_DrawID; drawCount 4 stride 32 with an empty command, indexed, with/without GS, 2000 no-GS, 500 GS), lavapipe
  refs written, all 6 FAIL with gl_DrawID forced to 0 (they discriminate), old 27 refs unchanged; on install-step5a
  27/27 direct + --indirect, mdi SKIP, 0 faults. New lists: `vk-cts/lists/mdi-7a.txt` (552: indirect_draw without
  *_count, shader_draw_parameters, multiview draw_indirect*, api.command_buffers *indirect*; install-step5a = 321
  Pass / 231 NotSupported / 0 fail) and `gs-step6-sample.txt` (1488 GS cases outside dEQP-VK.geometry, every Nth of
  binding_model.shader_access, synchronization*.op, draw, pipeline, spirv_assembly, clipping; no tess/multiview).
  `gs-flagon.sh` now uses PANVK_G52_GEOMETRY=1, runs swvs_test only with SWVS=1, adds mdi-7a, gs-step6-sample and the
  5935 baseline with the switch on (old script: vk-cts/results/gs-flagon-step5.sh). Next: Jordan restores the three
  .md files, then gs-check + gs-flagon on a frozen build, then commits (6 and 7a separately).
- 2026-12-14 night: `gs-check step6a` (tree = the reviewed diff; build/ was already current, library linked 17:59 after
  the last edit 17:47, so only installed; the 12 changed objects recompiled by hand: 0 warnings): layer test 18/18
  PASS, switch off 0 of 5935 changed, 0 faults. `gs-flagon step6a` (switch on): gs-step3 84/10, gs-step4 104/2,
  extra 470 Pass/12 NotSupported (was 406/76), adj 40/304, mdi-7a 427 Pass/125 NotSupported/0 fail (step5a: 321/231),
  gs-step6-sample 371 Pass/1117 NotSupported/0 fail, 5935 baseline with the switch on 0 changed, 0 faults anywhere.
  `test/gs` first run: 3 no-GS mdi cases failed -> **UPSTREAM panvk JM BUG** (not from steps 0-7a, same on
  install-base, direct and indirect): without a GS, a draw whose shaded vertex range starts above 0 (firstVertex > 0,
  vertexOffset > 0, or an indexed draw whose smallest index > 0) with instanceCount > 1 reads the wrong per-instance
  attribute element (firstVertex 3 + 3 instances from 2: every instance gets OFFS[5..7]; 3 vertices x 2 instances from
  firstVertex 3: instance 1 reads OFFS[4]). firstVertex 0 + instances, or one instance with any firstVertex, are fine;
  GS draws are fine (the SW VS fetches attributes itself). CTS's 1040 instanced cases in the baseline do not hit it.
  Code is Jordan's to look at (instance-rate attribute divisor vs offset_start / padded count). `test/gs`: mdi tables
  changed to avoid that combination (MDI_TRIS {3,2,0,0},{0,1,3,0},{3,1,3,1},{6,1,6,0}; MDI_IDX on S_TRIS with
  IDX_MDI), new `known` field: `firstvtx_inst`, `minidx_inst` print KNOWN (not counted; they say when they pass).
  Draw-ID-forced-to-0 copy still fails all 6 mdi cases. Final `test/gs` on install-step6a: 35 cases, 0 failed, 2 known,
  in all four modes, 0 faults (results/gs-test-step6a-c-*.txt). Next: Jordan commits 6 and 7a; then committed tree vs
  tested tree, gs-percommit, messages; then 32-bit + DXVK.
- 2026-12-14 night, checklist pass (Jordan: "go over the checklist and check off completed task"): `vk13_test` run on
  install-step6a, 8/8 PASS with the switch off and on. GS sample v1 had 306 `multi_draw` picks (VK_EXT_multi_draw,
  never runnable); list rebuilt (v1 kept as `vk-cts/results/gs-step6-sample-v1.txt`), the 356 new cases run on
  install-step6a: 58 Pass/298 NotSupported/0 fail, 0 faults (results/gs-step6-sample-new-step6a). Ticked: step 6
  switch, limits, hooks removed, 200 geometry + baselines + vk13_test, GS sample; 7a. Open: 32-bit + FEX + struct
  comparison, DXVK/Portal 2, install/upstream decision (Jordan).
- 2026-12-15 00:00, review of the step 7 tessellation work in the tree (Jordan: "Check the code"). Uncommitted, on top
  of the still-uncommitted 6 + 7a: +813/-43 in 13 files (TCS/TES compile, `tessellator.cl` kernels for v7, a GPU job
  patcher for indirect grids, the JM frontend `panvk_tess_prepare_frontend`/`panvk_cmd_draw_tess`, opt-in
  `PANVK_G52_TESSELLATION`). Saved as `vk-cts/results/gs-step7-tess-wip.diff` (the tested 6a diff still applies under
  it). The scripts in `/tmp/panvk-step6` (`prepare-7a.py` 17:20, `tess-source` + `make-tess-patch.py` /
  `clean-tess-draft.py`, applied 21:10) generated the 6/7a and tess source: trailer = `Generated-by: LLM` unless Jordan
  says otherwise. That session's results: tess sample 265 = 140 Pass/125 NotSupported/0 fail, descriptors 55 = 31/24/0,
  its tess-test 4 cases direct + indirect, two 5935 baselines 0 changed, no faults in its kernel logs. All point-mode
  cases in its sample were NotSupported (vertex-pipeline stores). Compile check: the 21 changed objects (v6/v7/v10/v12
  + pan_compile.c) rebuilt out of tree: 0 warnings. Found by reading (not run yet): (1) meta ops drop the TCS/TES: the
  runtime binds NULL for them with the meta pipeline, `meta_gfx_start/end` save/restore only VS/FS/GS
  (`panvk_vX_cmd_meta.c:176`, `:249`) -> after ClearAttachments/blit a still-bound tess pipeline draws its VS with the
  patch list; (2) the VS<->TES swap marks only VS dirty, but JM relinks only on `fs_user_dirty || GS`
  (`jm/panvk_vX_cmd_draw.c:1821`) -> stale link when the FS object is shared (GPL fast-link, DXVK); (3) without a GS,
  `panvk_get_raster_prim` returns the patch list: point mode gets point size 0.0 (PRIMITIVE_SIZE size_array =
  draw->psiz = 0, no array format), isolines ignore the line width; (4) the frontend writes `sysvals.desc.sets[i]` and
  `draw_id` directly (`:2730`, `:2734`), so the raster draw's `set_gfx_sysval` sees no change and FS push uniforms
  keep an old set address after a rebind (SSBOs in the FS); (5) `pan_compile.c:362` makes every v7 libpan kernel
  `MESA_SHADER_KERNEL`, incl. Gallium Panfrost's `panlib_indirect_dispatch` / `panlib_copy_mem` (GL not tested);
  (6) limits are 128/128/120/4096/128/128, not the Vulkan minimum this plan asked for. Fixes are Jordan's.
- 2026-12-15 00:20, board tests for review findings 1-4 (Jordan: "write the board tests for those four bugs"): new
  `test/tess` (tess_test.c, lavapipe references in `ref/`, each case in its own process, so an assert does not stop
  the run). The tree was the reviewed one (tree 04a8c139), frozen as `install-step7-tess-wip` (gs-check steps, 0
  warnings, diff `results/gs-step7-tess-wip.diff`). Run with `PANVK_G52_GEOMETRY=1 PANVK_G52_TESSELLATION=1
  PANVK_DEBUG=sync`, shader cache off: 14 cases, 5 failed, 0 faults (`test/tess/out/run-step7-tess-wip.txt`).
  (1) CONFIRMED: `clear_attach` and `blit` abort in `translate_prim` (`jm/panvk_vX_cmd_draw.c:999`) on the draw after
  the meta op. `clear_rebind` (pipeline bound again) passes. A full-image ClearColorImage binds no pipeline (load-op
  clear), so it cannot show this bug. (2) CONFIRMED and OLDER THAN THE TESS WORK: `gpl_vs_then_tess` gives a black
  second quad; `gpl_vs_then_solo` (two plain VS pipelines, shared FS, no tessellation) fails the same way on
  install-step6a and on install-base (upstream at 8a9009e0482c, which relinks only on `fs_user_dirty`). So this is an
  upstream JM bug for GPL fast-link with a shared FS. DXVK uses fast-link. `gpl_tess_then_vs` happens to pass;
  `gpl_tess` and `mono_vs_then_tess` pass. (3) Half confirmed: `isolines_wide` draws 1-px lines for lineWidth 3
  (cover 192/576). Point mode is fine: the trace shows "Point size array format: None, Fixed Sized: 1.0", so the
  "size 0.0" in the review was wrong. Points can only be size 1 here anyway (shaderTessellationAndGeometryPointSize is
  off). The Bresenham MSAA check was not tested. (4) NOT A BUG on JM, finding withdrawn: JM uploads the VS and FS
  push uniforms again on every draw from `gfx->sysvals` (`:2019-2031`), so a directly written set address still
  reaches the FS. FS_PUSH_UNIFORMS gates only CSF. `ssbo_rebind` passes and stays as a guard.
- 2026-12-15 01:05, vkmark A/B (Jordan: "run the vkmark A/B comparison"): vkmark has only vertex + fragment shaders, so
  this checks the ordinary draw path for slowdowns, not the new features. install-base, install-step6a off/on and
  install-step7-tess-wip off/on, 3 rounds with the order rotated, default run (13 scenes x 10 s, 800x600 on xrdp :10,
  DRI3), `tools/vkmark-ab.sh` + `tools/vkmark-ab-summary.py`, results in `runs/vkmark-ab-20261215/` (summary.txt).
  Scores (median): base 517, 6a 497, 6a-on 503, 7 501, 7-on 506. Round 1 was low for every config (476-499).
  Rounds 2-3: 497-520, with up to 18 points between two runs of the same config. No regression shows above the
  noise (about +/-4%). step7 with the switches off was below base in 6 scenes on every run, but step7 with them on,
  which runs the same code for these draws, was not, so it reads as drift. 0 faults (2 shrinker lines).
- 2026-12-15, split of the tested 6a diff for committing (Jordan: "commit 6 and 7a from the tested diff"). Claude did
  not commit: Mesa's AGENTS.md says agents make no changes in `src/panfrost`/`src/poly`, and Jordan commits and writes
  the messages himself. Prepared `vk-cts/results/gs-step6-commit6.patch` (on 0a3b5d782e3a, hook dropped: switch +
  limits, removes the hook-only non-GS path of `panvk_draw_prepare_sw_vs_job`) and `gs-step6-commit7a.patch` (CPU
  drawCount loop, v7 `draw_id` sysval, multiDrawIndirect on v7). Dry run in a temp index: 6 -> tree e90fe614d7ef,
  then 7a -> 68fe5752f981 = the tested tree. Commit 6 alone compiles (jm draw v6/v7, physical_device v6/v7/v10/v12,
  0 warnings). The commands are in the chat: `git reset` (mixed) to 0a3b5d782e3a, `git apply --cached`, plain
  `git commit` twice. No file is touched, so the tess WIP stays and nothing rebuilds.
- 2026-12-15 02:30, commits checked (Jordan: "Check the commits"): step 6 `09e91502d521` (tree e90fe614 = the split)
  and 7a `632681fa1757` (tree 68fe5752 = the tested `install-step6a` tree) on `0a3b5d782e3a`; the hook is out of the
  branch, kept as `g52-geometry-pre6`. `gs-percommit.sh 0a3b5d782e3a..g52-geometry`: both compile alone, 0 warnings
  (plus physical_device v6/v7/v10/v12 for step 6 earlier). Messages: subject + `Generated-by: LLM`, no body; reset and
  both commits in the same second (01:57:04), so made by a script. The tess WIP is unchanged on top (tree 04a8c139).
- 2026-12-15, review of another session's frozen checks of the WIP (`mesa-panvk-gs/build/g52-review.iECtP1`, pasted
  by Jordan), checked against its logs: board results = `test/tess` (plus `gpl_vs_then_solo` failing on
  install-step6a); limits as stated; libpan stage-only change and GL ES smoke as stated; baselines, lists, vk13 and 0
  faults as stated. Two corrections: its "both modes" are geometry on with tessellation off/on (not all switches off);
  DXVK's 10_1 -> 11_0 is DXVK's count before its baseline checks, the real device creation gives feature level 0 in
  both modes (no transform feedback). Details under 7c, 7e, 7f and Astroneer.
- 2026-12-15, parked (Jordan: "add the compute queue idea to the tracker but push it to the side"): a compute-only
  queue family on JM, written up under "Parked ideas". Not scheduled.
- 2026-12-15 03:20, bug page (Jordan: "show me those tessellation bugs"). The tree had changed at 02:43:14 (4 files in
  0.4 s, a script; tree 5f3d9329): meta save/restore of TCS/TES (bug 1), `panvk_draw_raster_prim` for the TES output
  prim in the FS RSD and varyings (bug 3), tess limits at the Vulkan minimums. Frozen as `install-step7-tess-fix1`
  (0 warnings, diff `results/gs-step7-tess-fix1.diff`). `test/tess`, one run per build into `test/tess/runs/<build>`:
  step7-tess-wip 5 failed (as before), step7-tess-fix1 2 failed (`gpl_vs_then_tess`, `gpl_vs_then_solo` = bug 2),
  0 faults. `panvk_emit_tiler_primitive` still uses `panvk_get_raster_prim` for its point-size check: harmless while
  the TES variant reports no point-size write. Page with before/now images + code: claude.ai artifact "G52
  tessellation bugs" (source `test/tess/report/index.html`).
- 2026-12-15 04:10, step 7 commit checked (Jordan: "Check the commits the bug should be fine now"). `158391293ccc`
  03:27 "panvk: Add opt-in v7 tessellation support", on `632681fa1757`, 15 files +850/-47, tree = the 02:43 tree
  (`install-step7-tess-fix1`) + the relink fix (`|| gfx_state_dirty(cmdbuf, VS)` at `:1832`) + `:1029` on the new
  helper. Message: subject + `Assisted-by: LLM` + `Co-authored-by: Copilot`, no body (6/7a use `Generated-by: LLM`).
  gs-percommit 0 warnings (v6/v7/v10). Chain `gs-check` + `gs-flagon` + new `vk-cts/tess-flagon.sh` (lists copied to
  `vk-cts/lists/tess-sample.txt`, `tess-descriptors.txt`) on `install-step7-tess`: all clean, see 7f. VS dirty is set
  only by a real VS bind change, meta end and the TES swap; CSF has no varying link, so the fix is JM-only. 7b-7f
  ticked. Bug page republished with the commit's images + checks.
- 2026-12-15 04:25: handoff brought up to date: new "Where things stand" section (steps 0-7 committed; open = the
  three step 6 boxes, 32-bit now incl. the tess structs), branch-state results from `install-step7-tess`, step 6/7
  "where to start" sections retitled as the plans as written, `tess-flagon.sh` in the command list.
- 2026-12-15 05:55, install everywhere (Jordan: "Make the install system wide steam and all for all upgrades").
  `panvk13/build-step7-release.sh`: clean worktree `mesa-panvk-step7` at `158391293ccc`; arm64 (0 warnings, sha256
  7a594b48), host tools from it into `x86-mesa-panvk/hostbin-158391293c` (the old `hostbin-fp16` predates the compiler
  changes of steps 1-7), x86_64 (0 warnings, 267e44e3), i386 (4 known atomic-alignment warnings, 00172880);
  `libpan_shaders_v6..v14.c` identical in all three. Struct layouts: 29 structs identical on the three ABIs. arm64
  stage (`test-stage-arm64.sh`): switches off/on features as expected, vk13_test, fp16, probe 13/0, nullrp modes 1+2,
  `test/gs`, `test/tess` 14/14, 0 faults; ICD/drirc identical to /usr/local. FEX (temp ICD, both arches): vk13_test
  off/on, fp16, `test/gs`, `test/tess` 14/14 on the Mali (i386 also probe + nullrp), 0 faults. Steam copies installed
  (old stages kept as `stage-<arch>-7db7eb1717`); rootfs ICD check vk13_test + tess_test pass. Root step 310 written
  and pinned (`--check` OK); Jordan runs it, then logs in again. Step 6 32-bit box ticked.
- 2026-12-15 06:30, "what would it take for full step 7 tessellation": whole `dEQP-VK.tessellation` group (1114,
  `vk-cts/lists/tess-full.txt`, `vk-cts/tess-full.sh`) on `install-step7-tess`, both switches on. As shipped: 195 Pass,
  919 NotSupported, 0 fail, 0 faults. With `pan_force_enable_shader_atomics=true` (env override of the driconf option,
  turns on `vertexPipelineStoresAndAtomics`): 503 Pass, 606 NotSupported, **5 Fail**, 0 faults. The fails are new tess
  bugs: (a) 4 × `invariance.outer_edge_symmetry.isolines_{equal,fractional_odd}_spacing_{cw,ccw}` "set of mirrored
  edges isn't equal" (line mode only; the `_point_mode` and fractional_even cases pass; the test also has a GS);
  (b) `misc_draw.tess_factor_barrier_bug`, image mismatch (TCS barrier between writing and reading tess factors).
  Still NotSupported: 568 `tess_io` need `multiViewport` (v7 has one viewport), 25 `VK_EXT_shader_object`, 13 point
  size (`shaderTessellationAndGeometryPointSize`, problem 5). None of those three is a tessellation feature.
- 2026-12-15 evening, "Astroneer is installed and steam is up": Steam runs under FEX as process `exe`, so
  `pgrep -x steam` never saw it; the five GPU scripts (gs-flagon, tess-flagon, tess-full, test-stage-arm64,
  vkmark-ab) now also check `steamwebhelper` like the NPU ladders (the 11:36 tess-full runs were before Steam
  started at 20:51). Root step 310 not run yet. Astroneer = Proton Experimental 11.0-100, DXVK v3.2.1. Probe layer:
  x86_64 build, transform feedback stand-in, GS replacement only without a real GS, tess pipelines counted
  (`dxvk-probe/README.md` "Astroneer setup"; lavapipe check PASS). Hook `dxvk-probe/astroneer-vulkan.sh on` (Proton
  user_settings.py, Astroneer only). First launch by Jordan pending.
- 2026-12-26 evening, "Astroneer talk with the other sessions" (heads-up sent to all four sessions; the "Astroneer on
  upgraded Mesa driver" session sends "done"). Four launches (Jordan's first, then by me via `steam://rungameid`):
  hook bug (no SteamGameId -> read STEAM_COMPAT_APP_ID too), layer not loaded (pressure-vessel's VK_LAYER_PATH makes the
  loader ignore VK_ADD_LAYER_PATH -> hook prepends to VK_LAYER_PATH), then DXVK 3.2.1 wanted descriptorIndexing (panvk
  v9+ only; layer now fakes the 4 bits, details `dxvk-probe/README.md` "First launches"). **Run 4: DXVK created a D3D11
  feature level 11_0 device on the G52 with geometryShader + tessellationShader from the driver itself (the
  switches), swapchain 1600x900, first frame presented, 0 faults.** Stopped at the expected wall: `Cannot create
  texture: Format 83` = BC5_UNORM -> UE4 fatal error. No hull/domain shaders seen yet (only 1 pipeline before the
  stop). Next step is Jordan's pick (BC stand-in in the layer / real transcoding / BC emulation in panvk).
- 2026-12-26 ~20:00, Jordan picked the BC stand-in (layer, not Mesa): BC4/BC5 -> EAC R11/RG11, BC7 -> ASTC 4x4,
  BC6H -> ASTC 4x4 HDR, flat constant blocks. **Run 5 got past the BC wall**, presented the first frame, then hit one GPU
  job fault about 16 s later (`DATA_INVALID_FAULT`, js=1 = vertex/tiler/compute) -> `PANVK_DEBUG=sync` abort -> Wine
  hang, game stopped by me. Which command faulted is unknown; candidates include panvk's compute-based copy into
  EAC/ASTC images, the GS/tess compute paths (0 tess pipelines counted by frame 1), or anything else new after frame 1. Run 6 (Jordan's OK
  pending) uses the layer's submit log to name the faulting submit. Details `dxvk-probe/README.md` "First launches" 5-6.
- 2026-12-26 20:14, run 6 (Jordan's OK): same fault at the same job address. The faulting submit holds DXVK's first resource
  relocation (54 image->image copies + 68 buffer copies, memory defrag/eviction). panvk v7 does image copies with
  compute (js=1), so a compute image copy of one of those images is the main suspect (3D 16^3 and 3D 1x1x1
  2D_ARRAY_COMPATIBLE images, D32S8 1x1, 2D colour). Not related to the BC stand-in. This is Jordan's code
  (src/panfrost); next: name the job (PANVK_DEBUG=trace) or replay S8's copies in a board test with Steam closed.
- 2026-12-26 20:24, run 7 (PANVK_DEBUG=sync,trace, Jordan's OK) **corrected that**. The faulting job is panvk's v7
  descriptor-copy compute job (`bifrost/panvk_vX_meta_desc_copy.c`) with ONE workgroup of 2050 threads: DXVK's fixed
  2048-sampler heap + 2, which exists only because the probe layer fakes descriptor indexing. The image copies were
  innocent. Fixed in the layer (heap binding cut to 128 = panvk v7's maxPerStageDescriptorSamplers; writes past it
  dropped and counted). Not a panvk bug within its advertised limits. Note for Jordan if v7 ever gets real descriptor
  indexing: that dispatch is `pan_pack_work_groups_compute(..., 1,1,1, copy_count,1,1)` with only an assert (< 1023)
  guarding it; it would need splitting into workgroups. Run 8 with the cut is waiting for Jordan's OK.
- 2026-12-26 20:37, run 8 (Jordan's OK): **Astroneer's 3D main menu renders on the G52**, 0 GPU faults, 615 pipelines,
  64 BC stand-ins, sampler heap indices 0-43 of 128. About 2 FPS with PANVK_DEBUG=sync. No hull/domain (tess) pipelines
  yet; in-game is the next test (Jordan's call: a new game, not his SAVE_1, because Astroneer autosaves).
  Jordan then drove the menus himself: ~1 FPS, GPU-bound (~7 submits/frame at ~150-175 ms each), still rendering at
  1920x1080 because borderless fullscreen ignores the 720p setting; 41 full load+store passes in the slowest submit.
  Quit cleanly at 22:26 with 0 faults, still no tess pipelines.
- 2026-12-26 22:53, run 9 (speed run, Jordan's OK): no sync/logging, exclusive fullscreen 1280x720, all low. Menu again,
  0 faults; loading screens ~37 FPS, menu ~2-3 FPS. Now memory-bound, not GPU-bound: 1.57 GB of GPU buffers resident in
  3.7 GB RAM, game memory in swap (51% iowait). Still no tess pipelines (needs in-game).
- 2026-12-29: **step 8 added** (Jordan: "I want to add BC4/BC5 support to the driver ... I'll spawn another code
  session since it might take a while"). Read this board's `TEXTURE_FEATURES_0` = `0xf7fe03fe`: BC1-BC3, ETC2/EAC and
  ASTC are in hardware, BC4-BC7 are not, so BC4/BC5 must be emulated. Plan and checkboxes in the step 8 section.
- 2026-12-31: **step 8 verified** (Jordan's code, uncommitted on `g52-geometry` 158391293ccc: 9 files +232/-10 plus the
  new `panvk_vX_meta_bc45.c`; switch `PANVK_G52_BC45=1`, v7 only; R8/RG8 decoded plane, forced linear, a third plane
  for UNORM/SNORM mutable images; compute decode after CmdCopyMemoryToImageKHR and CmdCopyImage2). Frozen as
  `install-step8` (`vk-cts/results/gs-step8.*`; the diff lacks the untracked file, so it is copied as
  `gs-step8.panvk_vX_meta_bc45.c`, sums in `gs-step8.sha256`). Results, 0 kernel faults in every run:
  - `gs-check.sh step8` (switch off): build OK, layer test 18/18, 5935 baseline 0 changed.
  - `vk-cts/bc45-flagon.sh step8` (new): `test/bc45` 12/12 on lavapipe and 12/12 on the G52, 0 mismatches;
    `lists/bc45-step8.txt` (new: every bc4|bc5 case of the mustpass, 8450) with the switch on 3544 Pass, 4905
    NotSupported, 1 Fail, with it off 8234 NotSupported + 216 Pass (switch gates everything); 5935 baseline with
    `PANVK_G52_BC45=1` and with all three switches on: 0 changed each.
  - The Fail: `image.host_image_copy.query.optimal.bc5_snorm_block` (the only BC format that test covers). CTS rule
    (vktImageHostImageCopyTests.cpp:2171): with hostImageCopy on, every non-depth format with SAMPLED_IMAGE in
    optimal tiling must also have HOST_IMAGE_TRANSFER. My 8.2 note said to leave it off; that was wrong. Fix options
    for Jordan: host copies for the emulated formats (raw plane + CPU decode into the linear decoded plane(s) with
    `util_format_rgtc*`), or accept it while the switch is opt-in. DXVK doesn't use host copies.
  - NotSupported is expected: ~1500 need `textureCompressionBC` (3D textures, pipeline sampler formats, transcoding;
    needs BC6H/BC7 too), the rest need copy_memory_indirect, filter_cubic, shader_object, sparse, blit destination,
    storage or attachments. Every runnable 2D `texture.compressed` case passes (24/24).
  - Review: decoder matches `u_format_rgtc` (integer interpolation, -128 -> -127, selector split across the 32-bit
    boundary), partial blocks masked, decode inside the meta save/restore. `panvk_vX_meta_bc45.c` line 2 says
    "Copyright 2026 Google LLC" (likely from `vk_texcompress_etc2.c`): Jordan to set the header.
  - Left: the 8.2 fix or decision, the header, commit (Jordan), then 8.11 (Astroneer run; memory: mutable BC5 images
    get 3 planes = 5x the BC size).
- 2027-01-01: **step 9 added** (Jordan: "make a step 9 to add support for BC6/BC7"; he reboots for a new kernel and a
  known 20 W power supply first, then the Astroneer run for step 8). Same register: bits 14-16 clear, so BC6H/BC7 are
  emulated like BC4/BC5. Proposed: an OpenCL C decoder in libpan ported from `texcompress_bptc_tmp.h`, BC7 -> RGBA8
  and BC6H -> RGBA16F, then `textureCompressionBC` = true with the switch. Plan and checkboxes in the step 9 section.
