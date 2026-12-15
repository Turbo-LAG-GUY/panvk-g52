# Geometry shaders (then tessellation) on the G52: handoff for steps 6 and 7

Rewritten 2026-12-14 at the end of step 5 (steps 0-5 done and committed, nothing pushed); updated 2026-12-15 with
the step 7 tessellation WIP and the `test/tess` results. A new session starts here, then reads:
1. `GEOMETRY-STEPS-2-6.md`: status table, the step 6 and step 7 checklists, open questions, log (newest last). The
   step 2-5 sections there are history now; their log entries hold every result and decision.
2. `GEOMETRY-SHADER-PLAN.md`: why it works this way; "problem N" = its section 4.
3. `GEOMETRY-STEPS-0-1.md`: only if step 1 code needs explaining.

Keep this file, the tracker and memory `panvk-geometry-shader-plan.md` current after every step.

## Who does what (Panfrost AI policy, `docs/drivers/panfrost.rst`)

- **Jordan writes** every line in `src/panfrost`, `src/poly` and `src/compiler` (NIR), all commit messages, and anything
  that goes upstream. He commits himself. Nothing is pushed; pushing is his call. (He also uses Codex in this tree.)
- **Claude**: gives locations and snippets, reviews diffs, compile-checks, builds, runs tests and CTS, writes tests
  outside Mesa (`panvk13/test/`) and the scripts in `vk-cts/`, keeps the tracker, this file and memory current.
  **Never edits Mesa source.** Mesa's `CLAUDE.md` also forbids MRs or comments on Mesa's GitLab.
- Trailers: `Assisted-by: LLM` when Jordan wrote the code with Claude's help (all of steps 1-5 ended up so);
  `Generated-by: LLM` only if an LLM wrote it; never both in one trailer block. Check after every commit.
- Standing limits: GPU tests only through `panvk13/panvk13` (NPU guard); never run NPU jobs; no tests while Steam is
  running (`pgrep -x steam`); builds at `-j2` with `nice`; root steps (installing system-wide) are run by Jordan.

## How a step goes (worked for steps 1-5, keep it)

1. Jordan says "what do I need to change for step N". Claude reads the code at HEAD and gives file:line locations and
   short snippets, piece by piece, and writes the plan into the tracker's step section.
2. Jordan writes it and says "check it". Claude reviews `git diff` line by line (say what is right as well as wrong),
   compile-checks the changed objects, and looks for cases the tests do not cover yet: add them to `test/gs` and prove
   a suspected bug on the board before reporting it as one (step 5: `heap_tri`, `zero_idx_nogs`).
3. Full build, frozen: `vk-cts/gs-check.sh TAG` (flag off: layer test + 5935 CTS + fault count), then
   `vk-cts/gs-flagon.sh TAG` (flag on). **Ask Jordan not to edit during the build**; gs-check stops if the source changed.
4. Jordan commits (rewords and reorders himself). Claude checks: committed tree = tested tree (diff against
   `vk-cts/results/gs-TAG.diff` applied to the old HEAD, or the trees directly), each commit builds alone
   (`vk-cts/gs-percommit.sh RANGE`), messages (subject, body <= 75 columns, trailer), the throwaway hook is the top
   commit. If the code differs from what was tested, rebuild with a new TAG and rerun both checks.
5. Log it: tracker status row + Log entry, this file's branch table, memory.

Jordan's preferences: concise reviews; give a recommendation, not a survey; he wants each step really run on the board;
offer non-interactive rebase todos (`GIT_SEQUENCE_EDITOR="cp FILE"`) when a commit series needs fixing; long lines are
tolerated but he fixes them when told.

## Branch state (2026-12-14)

`~/Documents/AI_Projects/mesa-panvk-gs` (worktree; objects in `mesa/.git`), branch `g52-geometry`, on top of step 0
(`4ecf35b77a6c`, `7db7eb171733`):

| Step | Commits |
|---|---|
| 1 SW VS | `2a20161a7597` prepare, `3739c88f8fbc` lower VS NIR once, `bcea778c63a2` nir/divergence, `9067a785a801` SW VS variant, `b785129ba47c` pan/bi load_attr_pan in compute, `85fcc664a25e` SW VS inputs, `22c2e04485e8` SW VS job on JM |
| 2 first GS | `443ff2e134b4`, `97d0089514d6` nir/divergence; `56eeae7cbb13` GS variants; `e6e9ef52406d` bind + rasterize; `11352f12cd0e` static GS launch |
| 3 indexed/dynamic | `c6e4aceb2892` IDVS job deps (**upstream bug fix**); `64a2b1b1561b` poly vertex ID stride; `e3df6ec83b01` GS dynamic SSBOs; `95737430e0af` PrimitiveID discard; `68ba6f37e93c` indexed GS draws on JM |
| 4 layers/primID/adjacency/restart | `c74413e32c79` cube preload; `57fc60695f91` layer cull; `ce3240e8ee51` v7 PrimitiveID varyings; `d4d65fd49c2b` FS PrimitiveID; `c19174c21a20` adjacency on v7; `d0cb5fea6d3c` poly restart split; `895082484242` GS primitive restart |
| 5 indirect | `d7ce2a09aa65` skip empty indexed indirect draws (**upstream JM bug fix**, see Gotchas); `242949d8a8fc` SW VS base instance in the shader; `b8118794e38f` factor GS jobs (`panvk_add_gs_jobs`); `0a3b5d782e3a` indirect GS draws on JM |
| 6 opt-in | `09e91502d521` panvk: Make geometry shaders opt-in on v7 (`PANVK_G52_GEOMETRY=1`; hook dropped, kept as branch `g52-geometry-pre6` = `893cf8b7a706`) |
| 7a | `632681fa1757` panvk: Support multi-draw indirect on v7 (tree = tested `install-step6a`) |

Results at `install-step5a` (= HEAD): flag off 0 of 5935 changed; flag on `test/gs` 27/27 direct and `--indirect`,
`swvs_test` 36/36, geometry lists 84/10 + 104/2 Pass/NotSupported, extra lists 406/76 and 40/304, 0 GPU faults.
The **installed** driver everywhere (system + both Steam copies) is still step 0 (`git-7db7eb1717`).

**Step 6 + 7a (tested 2026-12-14, committed 2026-12-15 by a script, `Generated-by: LLM`, no message body):** `PANVK_G52_GEOMETRY=1` replaces the hook (v7 only, off by
default; gates `geometryShader` + limits); 7a = CPU loop over `drawCount` + v7 `draw_id` sysval, `multiDrawIndirect`
on for v7 without the switch. Tested as `install-step6a`: switch off and on 0 of 5935 changed, all lists 0 fail,
`test/gs` 35/0 failed (2 known upstream bugs), 0 faults. Details in the tracker log. To commit as two commits
(6 and 7a) without the hook: done, both commits checked (trees, gs-percommit 0 warnings).

**Step 7 tessellation WIP (found 2026-12-15, uncommitted, on top of 6 + 7a):** +813/-43 in 13 files, opt-in
`PANVK_G52_TESSELLATION=1`; saved as `vk-cts/results/gs-step7-tess-wip.diff` (the 6a diff still applies under it),
frozen as `install-step7-tess-wip`. Review + board tests (`test/tess`, 14 cases): 5 fail, 0 faults. Open bugs, fixes
are Jordan's:
1. **Meta ops drop the TCS/TES**: `meta_gfx_start/end` save/restore only VS/FS/GS (`panvk_vX_cmd_meta.c`), the runtime
   binds NULL TCS/TES with the meta pipeline; the next draw of a still-bound tess pipeline aborts in `translate_prim`.
   `test/tess clear_attach`, `blit` (control `clear_rebind`).
2. **No relink on a VS-only change** (upstream, see Gotchas): `gpl_vs_then_tess`, `gpl_vs_then_solo`.
3. **Isolines ignore lineWidth**: without a GS `panvk_get_raster_prim` is the patch list, so `draw->line_width` = 1.0
   (`jm/panvk_vX_cmd_draw.c`, varyings setup). `isolines_wide` (control `isolines`). Point mode is fine (trace: fixed
   size 1.0); the Bresenham MSAA check uses the same prim and was not tested.

Withdrawn after testing: stale FS push uniforms after a set rebind (JM re-uploads them every draw, see Gotchas).
Also from the review (not tested): `pan_compile.c` makes every v7 libpan kernel `MESA_SHADER_KERNEL`, including
Gallium Panfrost's; the limits are not the Vulkan minimums. Provenance: the `/tmp/panvk-step6` scripts generated the
6/7a and tess code (tracker log 2026-12-15), so the trailer is `Generated-by: LLM` unless Jordan says otherwise.
6 and 7a are committed; the tess WIP sits uncommitted on top. Next: fix 1-3, rerun `test/tess`, then 7f on a
frozen build (another session's frozen checks of 2026-12-15 are in the tracker log). **DXVK v2.0 creates no D3D11
device on panvk v7 at all (no transform feedback)**, so tessellation alone does not get D3D11 games running.

## How the GS works now (code map, names are stable, grep for lines)

- Shader side (`panvk_vX_shader.c`): the API VS gets a SW variant (compute, `panvk_nir_lower_vs_to_cs`,
  `lower_sw_vs_input_intr`: per-instance element = `base_instance + (divisor ? iid / divisor : 0)`); the GS compiles
  through poly into `rast` (a HW VS that re-runs the GS) and, for `DYNAMIC_INDEXED`, `main` (compute). Every
  triangle/line-input GS is `DYNAMIC_INDEXED` in poly; only point-input GS get the static shapes. Layer culling at each
  `EmitVertex` (`bcsel` on the position).
- Draw side (`jm/panvk_vX_cmd_draw.c`): `panvk_draw_prepare_gs_params` (direct, CPU counts, memory from the command
  pools) or `panvk_draw_prepare_gs_indirect_params` (GPU counts); `panvk_add_gs_jobs` adds, in order: restart unroll
  (`panlib_gs_unroll_restart` direct / `panlib_gs_unroll_indirect`), `panlib_gs_setup_indirect` (indirect only),
  `panlib_gs_patch_compute` + SW VS, `panlib_gs_patch_compute` + `main`; then per layer `rast` (direct: patched by
  `panlib_gs_patch_raster` when restart made counts GPU-side; indirect: the stock `panlib_draw_[indexed_]indirect_helper`
  with `cmd = &geometry_params.draw`).
- Kernels: `src/panfrost/libpan/draw_helper.cl` (all the `panlib_gs_*` and `panlib_gather_adjacency`), poly's
  `src/poly/geometry.h` and `src/poly/cl/restart.h`.
- Poly heap (128 MiB, device-wide) is used only by indirect draws; reset by a WRITE_VALUE job in the first batch that
  uses it (`cmd_init_poly_heap`). Every GS indirect draw runs in its own batch (split before if the heap is in use,
  always after), so the setup kernel's space check cannot race; draws that do not fit are dropped, not faulted.

## Gotchas (all steps; read before writing kernels or draw code)

- **Upstream JM instancing bug (found 2026-12-14, not fixed):** without a GS, a draw whose shaded vertex range starts
  above 0 (firstVertex/vertexOffset > 0, or smallest index > 0) with instanceCount > 1 reads wrong per-instance
  attributes; also on `install-base`. `test/gs firstvtx_inst` and `minidx_inst` reproduce it (print KNOWN). Keep new
  test cases clear of that combination unless they target it.
- **Upstream JM relink bug (found 2026-12-15, not fixed):** JM relinks varyings only on `fs_user_dirty` (step 2 added
  `|| GS`), not when only the VS changes. GPL fast-link pipelines share one FS object, so binding a pipeline with a
  different VS output layout keeps the old link: black output. `test/tess gpl_vs_then_solo` (no tessellation) fails on
  `install-base` and `install-step6a`. DXVK uses fast-link. The tess VS<->TES swap hits the same check.
- **JM uploads the VS and FS push uniforms on every draw** (`panvk_draw_prepare_*`, from `gfx->sysvals`), so writing a
  sysval directly is safe on JM; the `FS_PUSH_UNIFORMS` dirty bit only gates CSF.
- **A full-image `vkCmdClearColorImage` binds no pipeline** (vk_meta clears with the load op): use a blit or
  `vkCmdClearAttachments` to test meta pipeline binds.

- **Precompiled libpan kernels have no GPU model**: `bifrost_get_quirks` gets arch_minor 0, so v7 gets
  `BIFROST_LIMITED_CLPER`: `sub_group_broadcast`/`reduce`/`read_invocation` emit an 8-lane CLPER that asserts in
  `bi_pack.c`. Ballot is fine. Use `KERNEL(1)` with serial loops, or `KERNEL(8)` (one subgroup) + ballot only. Poly's
  `poly_prefix_sum` is hardcoded to 32-wide subgroups: do not use it. **Relevant for the step 7 tessellator kernels.**
- **JM `cmd_dispatch_prepare_tls` sets `wls.size` per dispatch**: a later WLS-0 kernel in the same batch cancels an
  earlier kernel's local memory (the step 4 gather page fault). Avoid real local-memory use in precomp kernels on JM
  (`KERNEL(8)` scratch in `poly_work_group_first_true` is unused with one subgroup, so it is safe).
- **IDVS padding**: instanced IDVS draws pad each instance to 4 vertices before `pan_padded_vertex_count`; any size
  estimate must do the same. Bifrost disables IDVS when the shader writes `gl_PointSize` (point output).
- **Upstream JM bug fixed in `d7ce2a09aa65`**: an 8/16-bit indexed indirect draw with `indexCount` 0 left min/max at
  0xffff/0, the range wrapped to ~4.29 G vertices: heap overflow, device lost (`test/gs zero_idx_nogs` crashes
  `install-base`). Like `c6e4aceb2892`, it can go upstream on its own (Jordan's call).
- **JM batches run strictly in order** (every submit waits on `queue->sync`), so per-batch heap resets are safe.
- **Secondary command buffers on JM are recorded with `vk_cmd_enqueue` and replayed into the primary**
  (`panvk_vX_device.c:471`): no special heap handling needed.
- **Job budget** in `prepare_draw`: GS draws need at most 10 + 3L jobs (indirect + restart, non-IDVS) against the
  reserved 8 + 5L (`gs_jobs = 6 + layer_count`, plus the `>=` slack). Re-check if a step adds jobs per draw.
- **Divergence analysis aborts on unknown intrinsics** (`nir_divergence_analysis.c`): every new poly intrinsic that
  reaches Bifrost needs a line there (step 7: the tessellation intrinsics).
- **Bifrost VERTEX-only paths** (`bifrost_nir.c` varying layout, `pan_nir_lower_vs_inputs`) and stage asserts in
  `bifrost_compile.c`: a shader lowered to COMPUTE skips/trips them (step 1: `load_attr_pan`). Expect more for TCS.
- **`load_view_index` asserts stage != COMPUTE on v7**: keep `multiviewGeometryShader` false.
- **Shader cache**: run flag-on tests with `MESA_SHADER_CACHE_DISABLE=true`.
- **Editing `panvk_shader.h` rebuilds every panvk file for 7 arches** (~10 min at -j2). Batch header edits.
- **vk_meta draws** compile through the same path; hooks must check `!cmdbuf->state.gfx.vk_meta`.
- **NIR_PASS** for single passes; multi-pass helpers are called directly.

## Tests and tools

- `panvk13/test/gs/gs_test` (Claude's, 35 cases vs lavapipe references in `ref/`, header lists the commands):
  `--indirect` runs every draw indirectly, `--compile` only builds pipelines, `--ref DIR [case...]` writes references
  with lavapipe (`VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json`, CPU only). Needs `PANVK_G52_GEOMETRY=1`
  from step 6 on (`PANVK_DEBUG=gs` before). 7a cases `mdi*` (drawid.vert tints by gl_DrawID); `known` cases print
  KNOWN and do not count.
  Covers static/dynamic shapes, instancing, indexed + firstIndex/vertexOffset/firstInstance, restart 16/32-bit, zero
  counts, GPU-written commands, 2 layers, 2000 draws, and three heap-limit cases.
- `panvk13/test/tess/tess_test` (Claude's, 14 cases vs lavapipe references, same harness and `--ref` as `test/gs`):
  each case runs in its own process (an assert does not stop the run) and is tagged `[bug N]` or `[control]`; needs
  `PANVK_G52_TESSELLATION=1` (cases skip otherwise, except `gpl_vs_then_solo`, which runs on any build). Exit 0 pass,
  1 fail/crash, 2 setup, 3 skipped. On `install-step7-tess-wip`: fail `clear_attach`, `blit` (abort),
  `gpl_vs_then_tess`, `gpl_vs_then_solo`, `isolines_wide`; pass the other 9 (`out/run-step7-tess-wip.txt`).
- `panvk13` is a local git repo since 2026-12-15 (`master`, no remote): Claude commits tests and tracker changes there
  when Jordan asks. vkmark A/B across builds: `tools/vkmark-ab.sh OUTDIR` + `tools/vkmark-ab-summary.py OUTDIR`.
- `panvk13/test/swvs/swvs_test` (36 cases): needs the `sw_vs` hook (runs the SW VS before plain direct draws).
- `vk-cts/lists/`: `mdi-7a.txt` (552 multi-draw/DrawIndex cases), `gs-step6-sample.txt` (1538 GS cases outside
  `dEQP-VK.geometry`); `gs-step3.txt` (94) + `gs-step4.txt` (106) = the geometry tests; `gs-step4-extra.txt` (482:
  PrimitiveID/adjacency/pipeline cases), `gs-step4-adj.txt` (344, adjacency without a GS); `gs-baseline.txt` (5935).
- `PANVK_DEBUG=trace` (with `sync`) writes `pandecode.dump.*` in the current directory: decoded jobs after they ran,
  so GPU-patched fields (helpers) are visible. `BIFROST_MESA_DEBUG=shaders` dumps NIR/IR/disassembly.

```sh
# compile-check only the changed objects
cd ~/Documents/AI_Projects/mesa-panvk-gs
ninja -C build -j2 src/panfrost/vulkan/libpanvk_v7.a.p/jm_panvk_vX_cmd_draw.c.o \
  src/panfrost/vulkan/libpanvk_v6.a.p/jm_panvk_vX_cmd_draw.c.o \
  src/panfrost/vulkan/libpanvk_v7.a.p/panvk_vX_shader.c.o src/panfrost/vulkan/libpanvk_v10.a.p/panvk_vX_shader.c.o

# full build + freeze install-TAG + flag-off regression; refuses a used TAG (~5-10 min build + 8 min CTS)
cd ~/Documents/AI_Projects/vk-cts && ./gs-check.sh TAG > results/gs-TAG.log 2>&1
# flag-on checks on that build: test/gs (gs,sync / gs, direct / --indirect), --compile, swvs_test, 4 lists (~15 min)
cd ~/Documents/AI_Projects/vk-cts && ./gs-flagon.sh TAG > results/gs-TAG-flagon.log 2>&1
# each commit of a series compiles alone (JM draw v6/v7, shader v6/v7/v10, libpan CL v6/v7/v10 when it differs)
cd ~/Documents/AI_Projects/vk-cts && ./gs-percommit.sh 895082484242..HEAD

# by hand against a frozen build
I=~/Documents/AI_Projects/mesa-panvk-gs/install-TAG/share/vulkan/icd.d/panfrost_icd.aarch64.json
cd ~/Documents/AI_Projects/panvk13/test/gs
PANVK13_ICD=$I PANVK_DEBUG=gs,sync MESA_SHADER_CACHE_DISABLE=true ../../panvk13 ./gs_test [--indirect] [case...]
cd ../tess
PANVK13_ICD=$I PANVK_G52_GEOMETRY=1 PANVK_G52_TESSELLATION=1 PANVK_DEBUG=sync MESA_SHADER_CACHE_DISABLE=true \
  ../../panvk13 ./tess_test [case...]
```

Baseline for gs-check: 5935 tests, 4061 Pass, 1730 NotSupported, 144 Crash (one pre-existing query-pool assert).
Faults: `journalctl -k | grep -i panfrost` (gs-check and gs-flagon count them per run).

## Step 6: where to start (expose it, opt-in)

Today the GS is visible only through the hook `893cf8b7a706`, which holds:
- `PANVK_DEBUG=gs` (`panvk_instance.c`/`.h`) gating `.geometryShader = PAN_ARCH == 7 && PANVK_DEBUG(GS)`
  (`panvk_vX_physical_device.c:315`) and the GS limits (`:955-959`, already the Vulkan minimums 32/64/64/256/1024).
- `PANVK_DEBUG=sw_vs`: SW VS compiled for every VS (`panvk_vX_shader.c`, `|| PANVK_DEBUG(SW_VS)`) and run before plain
  direct and indirect draws (`jm/panvk_vX_cmd_draw.c`, two blocks guarded by `!draw->gs.active`).

Plan (tracker step 6 has the checklist):
1. A real opt-in switch, off by default, v7 only (name is Jordan's call, e.g. `PANVK_G52_GEOMETRY=1` or a driconf
   option), that sets `geometryShader` and the limits. Keep `shaderTessellationAndGeometryPointSize` (`:342`) and
   `multiviewGeometryShader` (`:377`) false. This becomes a normal commit; the hook is then dropped entirely.
2. Claude then updates the tests: `test/gs` and `gs-flagon.sh` use `PANVK_DEBUG=gs` (switch them to the new
   variable); `swvs_test` depends on the `sw_vs` hook and cannot run without it (decide with Jordan: keep a local,
   never-upstream test patch, or retire `swvs_test`, since `test/gs` exercises the SW VS through every GS draw).
3. Checks: the 200 geometry tests (`gs-step3` + `gs-step4` lists), the 5935 baseline with the switch off and on,
   `panvk13/test/vk13_test`, a sample of other groups that turn on with `geometryShader` (`binding_model.shader_access`,
   `pipeline.*`, `synchronization*`, `draw.*`; Claude makes the list, the full set is too long for this board).
4. 32-bit: `x86-mesa-panvk/build-i386-gs.sh` (i386 cross build for FEX/Steam), FEX tests, and a size/offset
   comparison of every CPU/GPU struct (`poly_*_params`, `poly_heap`, the `panlib_*_args`).
5. DXVK: with the switch on, turn off the probe layer's GS replacement and check the Portal 2 menu and HUD
   (`dxvk-probe/`, memory `dxvk-probe-portal2`).
6. Then Jordan decides about installing it system-wide (a root step) and about upstream (MR 38401, CSF-only GS draft,
   is the open question in the tracker).

## Step 7: where to start (tessellation, plus multiDrawIndirect on JM)

Read the tracker's Step 7 section (why: DXVK feature level 11_0 needs `multiDrawIndirect` and `tessellationShader`;
Astroneer; what `src/poly` already has; Honeykrisp as the model; pieces 7a-7f; risks).
- **7a first, it is small and independent**: `CmdDrawIndirect`/`CmdDrawIndexedIndirect` assert `drawCount == 1`
  (`jm/panvk_vX_cmd_draw.c:2746`, `:2778`). Loop over the draws on the CPU with `stride`; GS indirect draws already
  get a batch each, other indirect draws split the batch every ~1024 draws (comment at `:2556`). Then `multiDrawIndirect` (`panvk_vX_physical_device.c:320`,
  `PAN_ARCH >= 10` today) and `maxDrawIndirectCount` (`:993`) for v7. `drawIndirectCount` stays v10+ (not needed for
  11_0). Check: the multi-draw tests in `dEQP-VK.draw.*` (Claude makes the list) + the 5935 baseline; add a
  `drawCount > 1` case (with and without a GS) to `test/gs`.
- **State 2026-12-15**: 7b-7f exist as uncommitted WIP (see Branch state: 3 open bugs, `test/tess`). The plan below is
  what it was built from.
- 7b-7f: TCS/TES as panvk stages through `poly_nir_lower_tcs` / `poly_nir_lower_tes`, tessellator kernels from
  `src/poly/cl/tessellation.cl` compiled for v7 (a grep on 2026-12-14 found no direct `sub_group_*`/`poly_prefix_sum`
  calls in `tessellation.cl`; `restart.h` has them. Recheck everything it includes, see Gotchas), JM job chain TCS -> tessellator -> TES draw through the step 5 indirect path, opt-in switch, checks.
- Cheap experiment before 7b: the probe layer can advertise `tessellationShader` (and `multiDrawIndirect` after 7a) to
  see whether Astroneer creates hull/domain shaders and which BC formats it uploads (it also needs BC4-BC7, which the
  G52 lacks: a separate project).
