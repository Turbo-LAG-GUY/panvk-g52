// Check for panvk geometry shaders (../../GEOMETRY-STEPS-2-6.md), compared with lavapipe pixel by pixel. Step 2 added
// non-indexed direct draws; step 5 added indexed draws, restart, zero counts, two layers, many draws, a draw too big for
// the poly heap, and --indirect (every draw through vkCmdDraw[Indexed]Indirect, same references). Point-input GS compile to the static shapes (step 2); poly turns every triangle-input GS
// into DYNAMIC_INDEXED (the inlined poly_vertex_id_for_tri_class adds control flow before the emits), so pass, wire,
// two, strip, inst, primid and gs_then_plain need step 3.
// Step 7a added the mdi* cases: one indirect call with drawCount > 1, stride 32 (not tight), an empty command among
// them, and a VS that tints by gl_DrawID; they need multiDrawIndirect + shaderDrawParameters, else they SKIP.
// firstvtx_inst reproduces an upstream panvk JM bug found that day; it prints KNOWN and does not count as a failure.
//
//   VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json ./gs_test --ref ref [case...]   write references (CPU only)
//   PANVK13_ICD=... PANVK_G52_GEOMETRY=1 PANVK_DEBUG=sync MESA_SHADER_CACHE_DISABLE=true ../../panvk13 ./gs_test [case...]
//   (builds before step 6 used PANVK_DEBUG=gs,sync instead of PANVK_G52_GEOMETRY=1)
//   ... ./gs_test --compile [case...]   create every pipeline (and the cache round trip), submit nothing
//   ... ./gs_test --indirect [case...]  record every draw as an indirect draw (gpu_cmd and heap always are)
//
// lavapipe exports an empty VkPipelineCache, so `cache` FAILs there ("did not come from the cache"); only panvk's
// result means anything for that case.
//
// Every result is written to out/NAME.ppm; a failing case also gets out/NAME-diff.ppm (red = wrong pixel,
// yellow = edge pixel accepted because the same value is one pixel away in the other image).
// A layered case writes both layers into one image, layer 0 on top.
// Exit: 0 all PASS, 1 a case failed, 2 setup error, 3 a case was skipped: geometryShader not exposed
// (PANVK_G52_GEOMETRY=1 missing; then only the cases without a GS run, a harness check on the real GPU) or no
// multiDrawIndirect (the mdi* cases).
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
#define CK(x) do { VkResult r_ = (x); if (r_) { fprintf(stderr, "FAIL line %d: %s -> %d\n", __LINE__, #x, r_); exit(2); } } while (0)
#ifndef SHADER_DIR
#define SHADER_DIR "."
#endif
enum { W = 64, H = 64, TOL = 3, BG = 32, MAXL = 2 };   // background = 32/255, exact in unorm8; MAXL layers at most
static int IH = H;   // rows of the current image: H per layer

static VkPhysicalDevice pd; static VkDevice dev; static VkQueue q; static VkPhysicalDeviceMemoryProperties mp;
static VkCommandPool pool; static VkFence fence; static VkPipelineLayout layout;
static VkImage img; static VkBuffer vbuf, rbuf, xbuf, abuf, cbuf; static void *vmap, *rmap, *xmap, *amap, *cmap;
static int g_indirect;

typedef struct { float x, y; uint8_t c[4]; } vtx;   // binding 0, per vertex, 12 bytes
#define PX(p) (((p) + 0.5f) / 32.0f - 1.0f)          // pixel centre -> NDC (64 px)

// Vertex sections, each bound at its own offset in one vertex buffer.
static const vtx TRIS[12] = {
    {-0.9f, -0.9f, {255, 40, 40, 255}}, {-0.2f, -0.85f, {40, 255, 40, 255}}, {-0.6f, -0.2f, {40, 40, 255, 255}},
    {0.1f, -0.9f, {250, 200, 30, 255}}, {0.9f, -0.7f, {30, 200, 250, 255}}, {0.4f, -0.1f, {200, 30, 250, 255}},
    {-0.85f, 0.1f, {255, 255, 255, 255}}, {-0.3f, 0.2f, {128, 0, 64, 255}}, {-0.7f, 0.85f, {0, 128, 64, 255}},
    {0.2f, 0.3f, {90, 160, 220, 255}}, {0.85f, 0.15f, {220, 90, 160, 255}}, {0.6f, 0.9f, {160, 220, 90, 255}},
};
static const vtx PTS[5] = {
    {PX(10), PX(12), {255, 60, 60, 255}}, {PX(40), PX(9), {60, 255, 60, 255}}, {PX(20), PX(40), {60, 60, 255, 255}},
    {PX(50), PX(50), {255, 255, 60, 255}}, {PX(32), PX(30), {60, 255, 255, 255}},
};
static const vtx STRIP[6] = {
    {-0.9f, 0.0f, {255, 0, 0, 255}}, {-0.7f, -0.6f, {0, 255, 0, 255}}, {-0.4f, 0.1f, {0, 0, 255, 255}},
    {-0.1f, -0.5f, {255, 255, 0, 255}}, {0.2f, 0.2f, {0, 255, 255, 255}}, {0.6f, -0.4f, {255, 0, 255, 255}},
};
// 3 junk vertices (a big white triangle: visible if firstVertex is ignored), then 2 narrow triangles
static const vtx INST[9] = {
    {-1.0f, -1.0f, {250, 250, 250, 255}}, {1.0f, -1.0f, {250, 250, 250, 255}}, {0.0f, 1.0f, {250, 250, 250, 255}},
    {-0.15f, -0.8f, {255, 80, 0, 255}}, {0.15f, -0.8f, {0, 255, 80, 255}}, {0.0f, -0.1f, {80, 0, 255, 255}},
    {-0.15f, 0.1f, {255, 0, 128, 255}}, {0.15f, 0.1f, {128, 255, 0, 255}}, {0.0f, 0.8f, {0, 128, 255, 255}},
};
static const vtx PLAIN[6] = {
    {-0.5f, -0.5f, {240, 220, 0, 255}}, {0.5f, -0.45f, {240, 120, 0, 255}}, {0.0f, 0.5f, {120, 240, 0, 255}},
    {0.55f, 0.55f, {0, 90, 240, 255}}, {0.95f, 0.6f, {0, 240, 90, 255}}, {0.7f, 0.95f, {90, 0, 240, 255}},
};
// binding 1, per instance: [0] for plain draws, [2..4] for the instanced case, the rest junk
static const float OFFS[8][2] = {{0, 0}, {0.5f, 0.5f}, {-0.6f, 0}, {0, 0}, {0.6f, 0}, {0.3f, 0.3f}, {0.3f, 0.3f}, {0.3f, 0.3f}};

enum sec { S_NONE, S_TRIS, S_PTS, S_STRIP, S_INST, S_PLAIN, S_COUNT };   // S_NONE ends a case's draw list
static const struct { const vtx *v; uint32_t n; } SECS[S_COUNT] = {{0, 0}, {TRIS, 12}, {PTS, 5}, {STRIP, 6}, {INST, 9}, {PLAIN, 6}};
static VkDeviceSize sec_off[S_COUNT], offs_off;

// Index lists, each at its own offset in one index buffer. The first entries are junk, skipped by firstIndex.
static const uint16_t IDX_INST[8] = {7, 7, 2, 1, 0, 3, 4, 5};   // firstIndex 2, vertexOffset 3: INST's two triangles
static const uint16_t IDX_STRIP[10] = {9, 0, 1, 2, 3, 0xffff, 2, 3, 4, 5};   // firstIndex 1; the restart splits the strip
static const uint32_t IDX_STRIP32[10] = {9, 0, 1, 2, 3, 0xffffffff, 2, 3, 4, 5};
static const uint16_t IDX_PTS[5] = {4, 3, 2, 1, 0};
static const uint16_t IDX_MDI[10] = {9, 0, 1, 2, 5, 4, 3, 0, 1, 2};   // S_TRIS: tri 0 at 1, tri 1 at 4, tri 0 again at 7
enum ix { X_NONE, X_INST, X_STRIP, X_STRIP32, X_PTS, X_MDI, X_COUNT };
static const struct { const void *p; uint32_t bytes; VkIndexType type; } IDX[X_COUNT] = {{0, 0, 0},
    {IDX_INST, sizeof IDX_INST, VK_INDEX_TYPE_UINT16}, {IDX_STRIP, sizeof IDX_STRIP, VK_INDEX_TYPE_UINT16},
    {IDX_STRIP32, sizeof IDX_STRIP32, VK_INDEX_TYPE_UINT32}, {IDX_PTS, sizeof IDX_PTS, VK_INDEX_TYPE_UINT16},
    {IDX_MDI, sizeof IDX_MDI, VK_INDEX_TYPE_UINT16}};
static VkDeviceSize idx_off[X_COUNT];

// Per-instance offsets (binding 1): the OFFS table, or MAX_INST zeros, or MAX_INST offsets that move everything off
// screen. BIG_INST: instance count of the heap cases.
enum ib { I_OFFS, I_ZERO, I_AWAY };
#define BIG_INST (1u << 18)
#define MAX_INST (1u << 20)

// Multi-draw indirect (step 7a): command k of an mdi draw is MDI_TRIS[k % 4] (or MDI_IDX when indexed), MDI_STRIDE
// bytes apart; the padding between commands is zero, so a driver that reads them tightly draws nothing.
// MDI_TRIS: 1 triangle x 2 instances; an empty command; 1 triangle at instance 1 (firstVertex 3); 2 triangles.
// MDI_IDX (IDX_MDI, S_TRIS): tri 1 (indices 5 4 3); indexCount 0; tri 0 x 3 instances from 2; tri 2 at instance 1
// through vertexOffset 6. No command shades a vertex range that starts above 0 with several instances (firstVertex or
// vertexOffset > 0, or a smallest index > 0): that renders wrong on panvk JM without a GS even upstream (the
// firstvtx_inst and minidx_inst cases), and it is not what these cases test.
#define MDI_STRIDE 32
#define CMD_SLOT 65536   // bytes of indirect commands per draw entry (2000 x 32 fit)
static const uint32_t MDI_TRIS[4][5] = {{3, 2, 0, 0}, {0, 1, 3, 0}, {3, 1, 3, 1}, {6, 1, 6, 0}};
static const uint32_t MDI_IDX[4][5] = {{3, 1, 4, 0, 0}, {0, 1, 4, 0, 0}, {3, 3, 1, 0, 2}, {3, 1, 7, 6, 1}};

// first = firstVertex, or firstIndex when idx is set. ind: 1 = always indirect, 2 = indirect and the command is written
// on the GPU (vkCmdUpdateBuffer before the pass). times: draw d[0] that many times. mdi: one indirect call with
// drawCount = mdi and the drawid VS (count/inst/first/... unused, the MDI tables hold the commands).
typedef struct {
    const char *gs; VkPrimitiveTopology topo; enum sec sec; uint32_t first, count, inst, first_inst;
    enum ix idx; int32_t vtx_off; int restart; enum ib ib; int ind; uint32_t mdi;
} draw;
// known: a bug outside this work (upstream); a failure prints KNOWN and does not count, a pass says it may be fixed.
typedef struct { const char *name, *what; draw d[2]; int cache, layers, times; const char *known; } tcase;
#define PL VK_PRIMITIVE_TOPOLOGY_POINT_LIST
#define TL VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST
#define TS VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP
static const tcase CASES[] = {
    {"plain", "no GS at all (checks the harness)", {{0, TL, S_TRIS, 0, 12, 1, 0}}},
    {"quad", "point -> quad strip, STATIC_PER_PRIM", {{"quad", PL, S_PTS, 0, 5, 1, 0}}},
    {"pass", "pass-through triangles, DYNAMIC (triangle input)", {{"pass", TL, S_TRIS, 0, 12, 1, 0}}},
    {"wire", "triangle -> line strip, DYNAMIC (triangle input)", {{"wire", TL, S_TRIS, 0, 12, 1, 0}}},
    {"two", "2 triangles per input, DYNAMIC (triangle input)", {{"two", TL, S_TRIS, 0, 6, 1, 0}}},
    {"points", "point -> 2 points, no gl_PointSize", {{"points", PL, S_PTS, 0, 5, 1, 0}}},
    {"strip", "triangle-strip input, pass-through", {{"pass", TS, S_STRIP, 0, 6, 1, 0}}},
    {"inst", "3 instances, firstVertex 3, firstInstance 2", {{"pass", TL, S_INST, 3, 6, 3, 2}}},
    {"primid", "colour from gl_PrimitiveIDIn", {{"primid", TL, S_TRIS, 0, 12, 1, 0}}},
    {"gs_then_plain", "GS draw, then a no-GS draw, same command buffer", {{"pass", TL, S_TRIS, 0, 6, 1, 0}, {0, TL, S_PLAIN, 0, 6, 1, 0}}},
    {"plain_then_gs", "no-GS draw, then a GS draw, same command buffer", {{0, TL, S_PLAIN, 0, 6, 1, 0}, {"quad", PL, S_PTS, 0, 5, 1, 0}}},
    {"cache", "quad, pipeline from an exported + imported VkPipelineCache", {{"quad", PL, S_PTS, 0, 5, 1, 0}}, 1},
    // step 5
    {"idx", "indexed, firstIndex 2, vertexOffset 3, 3 instances from 2", {{"pass", TL, S_INST, 2, 6, 3, 2, X_INST, 3}}},
    {"idx_quad", "indexed points, STATIC_PER_PRIM", {{"quad", PL, S_PTS, 0, 5, 1, 0, X_PTS}}},
    {"tri", "point -> 1 triangle, STATIC_PER_INSTANCE, 2 instances", {{"tri", PL, S_PTS, 0, 5, 2, 0}}},
    {"restart", "16-bit strip split by a restart, firstIndex 1", {{"pass", TS, S_STRIP, 1, 9, 1, 0, X_STRIP, 0, 1}}},
    {"restart32", "32-bit strip split by a restart, 2 instances", {{"pass", TS, S_STRIP, 1, 9, 2, 0, X_STRIP32, 0, 1}}},
    {"zero_count", "vertexCount 0, then a GS draw", {{"two", TL, S_TRIS, 0, 0, 1, 0}, {"pass", TL, S_TRIS, 0, 6, 1, 0}}},
    {"zero_inst", "instanceCount 0, then a GS draw", {{"two", TL, S_TRIS, 0, 12, 0, 0}, {"pass", TL, S_TRIS, 0, 6, 1, 0}}},
    {"zero_idx", "indexCount 0, then a GS draw", {{"pass", TL, S_INST, 2, 0, 1, 0, X_INST, 3}, {"pass", TL, S_TRIS, 0, 6, 1, 0}}},
    {"zero_idx_nogs", "no GS: 16-bit indexCount 0, then a draw", {{0, TL, S_INST, 2, 0, 1, 0, X_INST, 3}, {0, TL, S_PLAIN, 0, 6, 1, 0}}},
    {"gpu_cmd", "indirect command written on the GPU", {{"two", TL, S_TRIS, 0, 6, 1, 0, .ind = 2}}},
    {"layered", "2 layers, gl_Layer = gl_PrimitiveIDIn & 1", {{"layer", TL, S_TRIS, 0, 12, 1, 0}}, .layers = 2},
    {"many", "the same GS draw 2000 times", {{"pass", TL, S_TRIS, 0, 12, 1, 0}}, .times = 2000},
    {"heap", "2^18 instances off screen (too big for the heap), then a GS draw",
     {{"two", TL, S_TRIS, 0, 12, BIG_INST, 0, .ib = I_AWAY, .ind = 1}, {"pass", TL, S_TRIS, 0, 6, 1, 0}}},
    // Near the heap size, off screen. heap_pts: point output writes gl_PointSize, so no IDVS and no padding.
    // heap_tri: 10^6 instances of 1 point -> 1 triangle (STATIC_PER_INSTANCE, 3 raster vertices per instance), 32 B of
    // VS outputs and 32 B of varyings (2 buffers, stride 16) per vertex: 128 MB by the setup kernel's estimate
    // (pan_padded_vertex_count(3) = 3), 160 MB if the raster helper pads each instance to 4 for IDVS: > 128 MiB.
    {"heap_pts", "5 x 2^18 points -> 2 points, off screen, then a GS draw",
     {{"points", PL, S_PTS, 0, 5, BIG_INST, 0, .ib = I_AWAY, .ind = 1}, {"pass", TL, S_TRIS, 0, 6, 1, 0}}},
    {"heap_tri", "10^6 x 1 point -> 1 triangle, off screen, then a GS draw",
     {{"tri", PL, S_PTS, 0, 1, 1000000, 0, .ib = I_AWAY, .ind = 1}, {"pass", TL, S_TRIS, 0, 6, 1, 0}}},
    // step 7a: multiDrawIndirect
    {"mdi", "no GS: drawCount 4, stride 32, gl_DrawID", {{0, TL, S_TRIS, .mdi = 4}}},
    {"mdi_idx", "no GS: indexed drawCount 4, 16-bit, indexCount 0 in it", {{0, TL, S_TRIS, .idx = X_MDI, .mdi = 4}}},
    {"mdi_gs", "pass GS: drawCount 4, stride 32, gl_DrawID in the SW VS", {{"pass", TL, S_TRIS, .mdi = 4}}},
    {"mdi_gs_idx", "pass GS: indexed drawCount 4, indexCount 0 in it", {{"pass", TL, S_TRIS, .idx = X_MDI, .mdi = 4}}},
    {"mdi_many", "no GS: drawCount 2000 (splits the batch), then a draw", {{0, TL, S_TRIS, .mdi = 2000}, {0, TL, S_PLAIN, 0, 6, 1, 0}}},
    {"mdi_many_gs", "pass GS: drawCount 500, then a GS draw", {{"pass", TL, S_TRIS, .mdi = 500}, {"quad", PL, S_PTS, 0, 5, 1, 0}}},
    // Found 2026-12-14 with the first mdi tables: without a GS, firstVertex > 0 (or vertexOffset > 0) together with
    // instanceCount > 1 makes the per-instance attribute read the wrong element (here every instance gets OFFS[5..7]);
    // firstVertex 0 or a single instance are fine. Same on install-base (upstream), direct and indirect.
    {"firstvtx_inst", "no GS: firstVertex 3 + 3 instances from 2", {{0, TL, S_INST, 3, 6, 3, 2}},
     .known = "upstream panvk JM: per-instance attributes wrong with firstVertex > 0 and instanceCount > 1"},
    {"minidx_inst", "no GS: indexed 3 4 5, vertexOffset 0, 3 instances from 2", {{0, TL, S_INST, 5, 3, 3, 2, X_INST}},
     .known = "upstream panvk JM: per-instance attributes wrong when the smallest index > 0 and instanceCount > 1"},
};
enum { NCASES = sizeof CASES / sizeof CASES[0] };

static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t t = 0; t < mp.memoryTypeCount; t++)
        if ((bits >> t & 1) && (mp.memoryTypes[t].propertyFlags & want) == want) return t;
    fprintf(stderr, "FAIL no memory type %x\n", want); exit(2);
}
static VkBuffer mkbuf(VkDeviceSize n, VkBufferUsageFlags u, void **map) {
    VkBuffer b; VkBufferCreateInfo ci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = u};
    CK(vkCreateBuffer(dev, &ci, 0, &b)); VkMemoryRequirements m; vkGetBufferMemoryRequirements(dev, b, &m);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, m.size,
                               memtype(m.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    VkDeviceMemory mem; CK(vkAllocateMemory(dev, &ai, 0, &mem)); CK(vkBindBufferMemory(dev, b, mem, 0));
    CK(vkMapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, map)); return b;
}
static VkShaderModule module(const char *name, const char *ext) {
    static uint32_t code[65536]; char path[512]; snprintf(path, sizeof path, "%s/%s.%s.spv", SHADER_DIR, name, ext);
    FILE *f = fopen(path, "rb"); if (!f) { perror(path); exit(2); }
    size_t n = fread(code, 1, sizeof code, f); fclose(f);
    VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = n, .pCode = code};
    VkShaderModule m; CK(vkCreateShaderModule(dev, &ci, 0, &m)); return m;
}
static VkPipeline mkpipe(const draw *d, VkPipelineCache cache, VkPipelineCreationFeedback *fb) {
    VkShaderModule vs = module(d->mdi ? "drawid" : "gs", "vert"), fs = module("gs", "frag"), gs = d->gs ? module(d->gs, "geom") : 0;
    VkPipelineShaderStageCreateInfo st[3] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main"},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main"},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_GEOMETRY_BIT, .module = gs, .pName = "main"}};
    VkVertexInputBindingDescription bd[2] = {{0, sizeof(vtx), VK_VERTEX_INPUT_RATE_VERTEX}, {1, 8, VK_VERTEX_INPUT_RATE_INSTANCE}};
    VkVertexInputAttributeDescription ad[3] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, 0}, {1, 0, VK_FORMAT_R8G8B8A8_UNORM, 8},
                                              {2, 1, VK_FORMAT_R32G32_SFLOAT, 0}};
    VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, 0, 0, 2, bd, 3, ad};
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = d->topo,
                                                 .primitiveRestartEnable = d->restart};
    VkViewport vp = {0, 0, W, H, 0, 1}; VkRect2D sc = {{0, 0}, {W, H}};
    VkPipelineViewportStateCreateInfo vps = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, 0, 0, 1, &vp, 1, &sc};
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                                                 .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1};
    VkPipelineColorBlendAttachmentState ba = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ba};
    VkFormat fmt = VK_FORMAT_R8G8B8A8_UNORM;
    VkPipelineRenderingCreateInfo ri = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1, .pColorAttachmentFormats = &fmt};
    VkPipelineCreationFeedbackCreateInfo fi = {VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO, &ri, fb};
    VkGraphicsPipelineCreateInfo ci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, fb ? (void *)&fi : (void *)&ri, 0,
                                       gs ? 3 : 2, st, &vi, &ia, 0, &vps, &rs, &ms, 0, &cb, 0, layout};
    VkPipeline p; CK(vkCreateGraphicsPipelines(dev, cache, 1, &ci, 0, &p));
    vkDestroyShaderModule(dev, vs, 0); vkDestroyShaderModule(dev, fs, 0); if (gs) vkDestroyShaderModule(dev, gs, 0);
    return p;
}
// cache case: compile into an empty cache, export it, import it into a new cache, create again from there
static VkPipeline cached_pipe(const draw *d, int *hit) {
    VkPipelineCacheCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO}; VkPipelineCache c1, c2;
    CK(vkCreatePipelineCache(dev, &ci, 0, &c1));
    vkDestroyPipeline(dev, mkpipe(d, c1, 0), 0);
    size_t n = 0; CK(vkGetPipelineCacheData(dev, c1, &n, 0)); void *data = malloc(n); CK(vkGetPipelineCacheData(dev, c1, &n, data));
    vkDestroyPipelineCache(dev, c1, 0);
    ci.initialDataSize = n; ci.pInitialData = data; CK(vkCreatePipelineCache(dev, &ci, 0, &c2));
    VkPipelineCreationFeedback fb = {0}; VkPipeline p = mkpipe(d, c2, &fb);
    *hit = !!(fb.flags & VK_PIPELINE_CREATION_FEEDBACK_APPLICATION_PIPELINE_CACHE_HIT_BIT);
    printf("  cache: %zu bytes exported, created again %s the imported cache\n", n, *hit ? "FROM" : "NOT from");
    vkDestroyPipelineCache(dev, c2, 0); free(data); return p;
}
static void img_barrier(VkCommandBuffer cb, VkImageLayout from, VkImageLayout to, VkAccessFlags sa, VkAccessFlags da,
                        VkPipelineStageFlags ss, VkPipelineStageFlags ds) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, sa, da, from, to, VK_QUEUE_FAMILY_IGNORED,
                              VK_QUEUE_FAMILY_IGNORED, img, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, MAXL}};
    vkCmdPipelineBarrier(cb, ss, ds, 0, 0, 0, 0, 0, 1, &b);
}
static int render(const tcase *c, VkImageView view) {
    VkPipeline p[2] = {0}; int hit = 1, layers = c->layers ? c->layers : 1;
    for (int i = 0; i < 2 && c->d[i].sec; i++) p[i] = c->cache ? cached_pipe(&c->d[i], &hit) : mkpipe(&c->d[i], 0, 0);
    VkCommandBufferAllocateInfo ca = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    VkCommandBuffer cb; CK(vkAllocateCommandBuffers(dev, &ca, &cb));
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; CK(vkBeginCommandBuffer(cb, &bi));
    // Indirect commands, CMD_SLOT bytes apart. ind == 2: the host copy stays zero and the GPU writes the real one.
    memset(cmap, 0, 2 * CMD_SLOT);
    for (int i = 0; i < 2 && c->d[i].sec; i++) {
        const draw *d = &c->d[i]; uint32_t cmd[5]; uint32_t n = d->idx ? 5 : 4;
        if (d->mdi) {
            for (uint32_t k = 0; k < d->mdi; k++)
                memcpy((char *)cmap + i * CMD_SLOT + k * MDI_STRIDE, d->idx ? MDI_IDX[k % 4] : MDI_TRIS[k % 4], n * 4);
            continue;
        }
        if (d->idx) { VkDrawIndexedIndirectCommand x = {d->count, d->inst, d->first, d->vtx_off, d->first_inst}; memcpy(cmd, &x, 20); }
        else { VkDrawIndirectCommand x = {d->count, d->inst, d->first, d->first_inst}; memcpy(cmd, &x, 16); }
        if (d->ind == 2) vkCmdUpdateBuffer(cb, cbuf, i * CMD_SLOT, n * 4, cmd);
        else memcpy((char *)cmap + i * CMD_SLOT, cmd, n * 4);
    }
    VkMemoryBarrier cmb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_INDIRECT_COMMAND_READ_BIT};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 0, 1, &cmb, 0, 0, 0, 0);
    img_barrier(cb, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    VkRenderingAttachmentInfo at = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = view,
                                    .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                    .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue.color.float32 = {BG / 255.f, BG / 255.f, BG / 255.f, 1}};
    VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {W, H}}, .layerCount = layers,
                          .colorAttachmentCount = 1, .pColorAttachments = &at};
    vkCmdBeginRendering(cb, &ri);
    for (int i = 0; i < 2 && c->d[i].sec; i++) {
        const draw *d = &c->d[i]; int indirect = d->ind || g_indirect;
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p[i]);
        VkBuffer bufs[2] = {vbuf, d->ib == I_OFFS ? vbuf : abuf};
        VkDeviceSize off[2] = {sec_off[d->sec], d->ib == I_OFFS ? offs_off : d->ib == I_AWAY ? MAX_INST * 8 : 0};
        vkCmdBindVertexBuffers(cb, 0, 2, bufs, off);
        if (d->idx) vkCmdBindIndexBuffer(cb, xbuf, idx_off[d->idx], IDX[d->idx].type);
        if (d->mdi) {
            if (d->idx) vkCmdDrawIndexedIndirect(cb, cbuf, i * CMD_SLOT, d->mdi, MDI_STRIDE);
            else vkCmdDrawIndirect(cb, cbuf, i * CMD_SLOT, d->mdi, MDI_STRIDE);
            continue;
        }
        for (int t = 0; t < (i == 0 && c->times ? c->times : 1); t++) {
            if (d->idx && indirect) vkCmdDrawIndexedIndirect(cb, cbuf, i * CMD_SLOT, 1, 20);
            else if (d->idx) vkCmdDrawIndexed(cb, d->count, d->inst, d->first, d->vtx_off, d->first_inst);
            else if (indirect) vkCmdDrawIndirect(cb, cbuf, i * CMD_SLOT, 1, 16);
            else vkCmdDraw(cb, d->count, d->inst, d->first, d->first_inst);
        }
    }
    vkCmdEndRendering(cb);
    img_barrier(cb, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy rg = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, layers}, {0, 0, 0}, {W, H, 1}};
    vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rbuf, 1, &rg);
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, 0, 0, 0);
    CK(vkEndCommandBuffer(cb));
    memset(rmap, 0x5a, W * H * 4 * MAXL);
    VkSubmitInfo su = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb};
    CK(vkQueueSubmit(q, 1, &su, fence)); CK(vkWaitForFences(dev, 1, &fence, 1, 60000000000ull)); CK(vkResetFences(dev, 1, &fence));
    vkFreeCommandBuffers(dev, pool, 1, &cb);
    for (int i = 0; i < 2; i++) if (p[i]) vkDestroyPipeline(dev, p[i], 0);
    IH = H * layers;
    return hit;
}

static void write_ppm(const char *path, const uint8_t *rgb) {
    FILE *f = fopen(path, "wb"); if (!f) { perror(path); exit(2); }
    fprintf(f, "P6\n%d %d\n255\n", W, IH); fwrite(rgb, 1, W * IH * 3, f); fclose(f);
}
static int read_ppm(const char *path, uint8_t *rgb) {
    FILE *f = fopen(path, "rb"); int w, h, m; if (!f) return 0;
    int ok = fscanf(f, "P6 %d %d %d", &w, &h, &m) == 3 && w == W && h == IH && m == 255 && fgetc(f) != EOF &&
             fread(rgb, 1, W * IH * 3, f) == W * IH * 3;
    fclose(f); return ok;
}
static int close3(const uint8_t *a, const uint8_t *b) {
    for (int k = 0; k < 3; k++) if (abs(a[k] - b[k]) > TOL) return 0;
    return 1;
}
static int near(const uint8_t *img3, int x, int y, const uint8_t *val) {   // val within one pixel of (x, y) in img3
    for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
        int xx = x + dx, yy = y + dy;
        if (xx >= 0 && yy >= 0 && xx < W && yy < IH && yy / H == y / H && close3(img3 + (yy * W + xx) * 3, val)) return 1;
    }
    return 0;
}
static int cover(const uint8_t *rgb) {
    int n = 0; for (int i = 0; i < W * IH; i++) n += rgb[i * 3] != BG || rgb[i * 3 + 1] != BG || rgb[i * 3 + 2] != BG;
    return n;
}

int main(int argc, char **argv) {
    const char *refdir = "ref"; int write_ref = 0, compile_only = 0, nsel = 0; const char *sel[64];
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--ref") && i + 1 < argc) { write_ref = 1; refdir = argv[++i]; }
        else if (!strcmp(argv[i], "--compile")) compile_only = 1;
        else if (!strcmp(argv[i], "--indirect")) g_indirect = 1;
        else if (nsel < 64) sel[nsel++] = argv[i];
    }
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app}; VkInstance inst;
    CK(vkCreateInstance(&ici, 0, &inst));
    uint32_t n = 1; VkResult er = vkEnumeratePhysicalDevices(inst, &n, &pd); if (er < 0 || !n) { fprintf(stderr, "FAIL no device\n"); return 2; }
    VkPhysicalDeviceProperties pr; vkGetPhysicalDeviceProperties(pd, &pr); vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    VkPhysicalDeviceVulkan11Features have11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    VkPhysicalDeviceFeatures2 have2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &have11};
    vkGetPhysicalDeviceFeatures2(pd, &have2); VkPhysicalDeviceFeatures have = have2.features;
    int have_mdi = have.multiDrawIndirect && have11.shaderDrawParameters;
    printf("device: %s, %s %s%s\n", pr.deviceName, write_ref ? "writing references to" : "comparing with", refdir,
           g_indirect ? ", every draw indirect" : "");
    if (!have.geometryShader) printf("geometryShader not exposed (panvk: PANVK_G52_GEOMETRY=1): only the cases without a GS run\n");
    if (!have_mdi) printf("multiDrawIndirect or shaderDrawParameters not exposed: the mdi cases SKIP\n");
    VkPhysicalDeviceVulkan11Features f11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, .shaderDrawParameters = have_mdi};
    VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &f11, .dynamicRendering = 1, .pipelineCreationCacheControl = 0};
    VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f13,
                                    {.geometryShader = have.geometryShader, .multiDrawIndirect = have_mdi}};
    float prio = 1; VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio};
    VkDeviceCreateInfo di = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f2, 0, 1, &qi};
    CK(vkCreateDevice(pd, &di, 0, &dev)); vkGetDeviceQueue(dev, 0, 0, &q);

    VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; CK(vkCreateCommandPool(dev, &pi, 0, &pool));
    VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; CK(vkCreateFence(dev, &fci, 0, &fence));
    VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; CK(vkCreatePipelineLayout(dev, &li, 0, &layout));

    VkDeviceSize vsize = 0;
    for (int s = 0; s < S_COUNT; s++) { sec_off[s] = vsize; vsize += (SECS[s].n * sizeof(vtx) + 63) & ~63; }
    offs_off = vsize; vsize += sizeof OFFS;
    vbuf = mkbuf(vsize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vmap);
    for (int s = 0; s < S_COUNT; s++) memcpy((char *)vmap + sec_off[s], SECS[s].v, SECS[s].n * sizeof(vtx));
    memcpy((char *)vmap + offs_off, OFFS, sizeof OFFS);
    rbuf = mkbuf(W * H * 4 * MAXL, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rmap);
    VkDeviceSize xsize = 0;
    for (int x = 1; x < X_COUNT; x++) { idx_off[x] = xsize; xsize += (IDX[x].bytes + 63) & ~63; }
    xbuf = mkbuf(xsize, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, &xmap);
    for (int x = 1; x < X_COUNT; x++) memcpy((char *)xmap + idx_off[x], IDX[x].p, IDX[x].bytes);
    abuf = mkbuf(2 * MAX_INST * 8, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &amap);
    memset(amap, 0, MAX_INST * 8);
    for (uint32_t i = 0; i < 2 * MAX_INST; i++) ((float *)amap)[2 * MAX_INST + i] = 5.0f;
    cbuf = mkbuf(2 * CMD_SLOT, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &cmap);

    VkImageCreateInfo ic = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
                            .extent = {W, H, 1}, .mipLevels = 1, .arrayLayers = MAXL, .samples = 1, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    CK(vkCreateImage(dev, &ic, 0, &img)); VkMemoryRequirements m; vkGetImageMemoryRequirements(dev, img, &m);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, m.size, memtype(m.memoryTypeBits, 0)};
    VkDeviceMemory imem; CK(vkAllocateMemory(dev, &ai, 0, &imem)); CK(vkBindImageMemory(dev, img, imem, 0));
    VkImageViewCreateInfo vci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                 .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView view, view2; CK(vkCreateImageView(dev, &vci, 0, &view));
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY; vci.subresourceRange.layerCount = MAXL; CK(vkCreateImageView(dev, &vci, 0, &view2));

    const char *outdir = write_ref ? refdir : "out"; mkdir(outdir, 0755);
    int fails = 0, ran = 0, skipped = 0, known = 0;
    for (int ci = 0; ci < NCASES; ci++) {
        const tcase *c = &CASES[ci]; int want = !nsel;
        for (int i = 0; i < nsel; i++) want |= !strcmp(sel[i], c->name);
        if (!want) continue;
        if ((!have.geometryShader && (c->d[0].gs || c->d[1].gs)) || (!have_mdi && (c->d[0].mdi || c->d[1].mdi))) {
            printf("%-14s SKIP  (%s)\n", c->name, c->what); skipped++; continue;
        }
        ran++; fflush(stdout);
        if (compile_only) {
            int hit = 1;
            for (int i = 0; i < 2 && c->d[i].sec; i++)
                vkDestroyPipeline(dev, c->cache ? cached_pipe(&c->d[i], &hit) : mkpipe(&c->d[i], 0, 0), 0);
            printf("%-14s compiled%s  (%s)\n", c->name, hit ? "" : ", NOT from the cache", c->what); fails += !hit; continue;
        }
        int hit = render(c, c->layers > 1 ? view2 : view);
        static uint8_t got[W * H * 3 * MAXL], ref[W * H * 3 * MAXL], diff[W * H * 3 * MAXL];
        for (int i = 0; i < W * IH; i++) memcpy(got + i * 3, (uint8_t *)rmap + i * 4, 3);
        char path[512]; snprintf(path, sizeof path, "%s/%s.ppm", outdir, c->name); write_ppm(path, got);
        if (write_ref) { printf("%-14s wrote %s  cover %d  (%s)\n", c->name, path, cover(got), c->what); continue; }
        snprintf(path, sizeof path, "%s/%s.ppm", refdir, c->name);
        if (!read_ppm(path, ref)) { printf("%-14s FAIL  no reference %s\n", c->name, path); fails++; continue; }
        int exact = 0, edge = 0, bad = 0, fx = -1, fy = -1;
        for (int y = 0; y < IH; y++) for (int x = 0; x < W; x++) {
            const uint8_t *g = got + (y * W + x) * 3, *r = ref + (y * W + x) * 3; uint8_t *d = diff + (y * W + x) * 3;
            d[0] = d[1] = d[2] = g[0] / 4 + g[1] / 4 + g[2] / 4;   // grey copy of the result
            if (close3(g, r)) exact++;
            else if (near(ref, x, y, g) && near(got, x, y, r)) { edge++; d[0] = 255; d[1] = 220; d[2] = 0; }
            else { if (!bad++) { fx = x; fy = y; } d[0] = 255; d[1] = d[2] = 0; }
        }
        int cg = cover(got), cr = cover(ref), cover_ok = abs(cg - cr) <= cr / 10 + 8;
        int ok = !bad && cover_ok && hit;
        printf("%-14s %s  exact %4d  edge %3d  wrong %4d  cover %4d/%-4d  (%s)", c->name,
               ok ? "PASS" : c->known ? "KNOWN" : "FAIL", exact, edge, bad, cg, cr, c->what);
        if (c->known) printf("\n               %s: %s", ok ? "passes now, the bug may be fixed" : "known bug", c->known);
        if (bad) {
            const uint8_t *g = got + (fy * W + fx) * 3, *r = ref + (fy * W + fx) * 3;
            printf("\n               first wrong pixel (%d,%d): got %d %d %d, want %d %d %d", fx, fy, g[0], g[1], g[2], r[0], r[1], r[2]);
        }
        if (!cover_ok) printf("\n               covered pixel count differs by more than 10%%");
        if (!hit) printf("\n               the pipeline did not come from the cache");
        printf("\n");
        if (!ok) { snprintf(path, sizeof path, "out/%s-diff.ppm", c->name); write_ppm(path, diff); if (c->known) known++; else fails++; }
    }
    if (!ran && !skipped) { fprintf(stderr, "no case matched\n"); return 2; }
    if (!write_ref) printf("%d cases, %d failed%s\n", ran, fails, compile_only ? " (compile only)" : "");
    if (known) printf("%d known-bug case(s) failed as expected (not counted)\n", known);
    return fails ? 1 : skipped ? 3 : 0;
}
