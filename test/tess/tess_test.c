// Board tests for the four bugs found by reading the step 7 tessellation work (review of 2026-12-15, tracker log),
// compared with lavapipe pixel by pixel like ../gs/gs_test.c. Each "bug N" case should fail until that bug is fixed;
// each "control" case avoids the trigger and must pass on any build, so a failing bug case is the bug, not the harness.
//   bug 1  meta ops (vkCmdClearAttachments, vkCmdBlitImage) unbind the TCS/TES; the pipeline is not rebound
//   bug 2  VS-only dirty does not relink: GPL fast-link pipelines share one FS object. Older than the tess work (upstream
//          JM relinks only on fs_user_dirty; step 2 added GS), so gpl_vs_then_solo hits it without tessellation
//   bug 3  no GS: the raster primitive is the patch list, so point mode gets size 0 and isolines ignore lineWidth
//   bug 4  the tess frontend writes the set address sysval directly, so the FS might keep the old set after a rebind.
//          Not a bug on JM, it turned out: the FS push uniforms are uploaded again on every draw. ssbo_rebind guards it.
// Every case runs in its own process (fork), so an assert or a crash in one case does not stop the others.
//
//   VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json ./tess_test --ref ref [case...]   write references (CPU only)
//   PANVK13_ICD=... PANVK_G52_TESSELLATION=1 PANVK_DEBUG=sync MESA_SHADER_CACHE_DISABLE=true ../../panvk13 ./tess_test [case...]
//
// Results in out/NAME.ppm; a failing case also gets out/NAME-diff.ppm (red = wrong pixel, yellow = edge pixel accepted
// because the same value is one pixel away in the other image).
// Exit: 0 all PASS, 1 a case failed or crashed, 2 setup error, 3 a case was skipped (feature not exposed).
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <signal.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#define CK(x) do { VkResult r_ = (x); if (r_) { fprintf(stderr, "ERROR line %d: %s -> %d\n", __LINE__, #x, r_); exit(2); } } while (0)
#ifndef SHADER_DIR
#define SHADER_DIR "."
#endif
enum { W = 64, H = 64, TOL = 3, BG = 32 };   // background = 32/255, exact in unorm8

static VkPhysicalDevice pd; static VkDevice dev; static VkQueue q; static VkPhysicalDeviceMemoryProperties mp;
static VkPipelineLayout layout; static VkDescriptorSet set_a, set_b;
static VkImage img, scratch; static VkImageView view; static VkBuffer rbuf; static void *rmap;

// A square given in pixels (edges on pixel boundaries), as push constants: NDC offset + size.
typedef struct { float off[2], size[2]; } pc_t;
#define SQ(x0, y0, x1, y1) {{(x0) / 32.f - 1, (y0) / 32.f - 1}, {((x1) - (x0)) / 32.f, ((y1) - (y0)) / 32.f}}
static const pc_t LEFT = SQ(4, 8, 28, 56), RIGHT = SQ(36, 8, 60, 56), MID = SQ(12, 8, 52, 56);
static const pc_t GRID = SQ(8.5f, 8.5f, 56.5f, 56.5f);   // tess coords k/4 land on pixel centres 8.5 + 12k

// tese NULL: no tessellation (VS + FS, a 4-vertex triangle strip). line: lineWidth.
typedef struct { const char *vert, *tese, *frag; float line; } pdesc;
static const pdesc P_QUADS = {"tess", "quads", "tess", 1}, P_PLAIN = {"tess", 0, "tess", 1}, P_SOLO = {"solo", 0, "tess", 1},
                   P_POINTS = {"tess", "points", "tess", 1}, P_ISO = {"tess", "isolines", "tess", 1},
                   P_ISO3 = {"tess", "isolines", "tess", 3}, P_SSBO = {"tess", "ssbo", "ssbo", 1};

enum { NEED_GPL = 1, NEED_WIDE = 2, NO_TESS = 4 };   // NO_TESS: runs without tessellationShader too
typedef struct { const char *name; int bug; const char *what; void (*rec)(VkCommandBuffer); int needs; } tcase;

static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t t = 0; t < mp.memoryTypeCount; t++)
        if ((bits >> t & 1) && (mp.memoryTypes[t].propertyFlags & want) == want) return t;
    fprintf(stderr, "ERROR no memory type %x\n", want); exit(2);
}
static VkBuffer mkbuf(VkDeviceSize n, VkBufferUsageFlags u, void **map) {
    VkBuffer b; VkBufferCreateInfo ci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = u};
    CK(vkCreateBuffer(dev, &ci, 0, &b)); VkMemoryRequirements m; vkGetBufferMemoryRequirements(dev, b, &m);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, m.size,
                               memtype(m.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    VkDeviceMemory mem; CK(vkAllocateMemory(dev, &ai, 0, &mem)); CK(vkBindBufferMemory(dev, b, mem, 0));
    CK(vkMapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, map)); return b;
}
static VkImage mkimg(uint32_t w, uint32_t h, VkImageUsageFlags u) {
    VkImageCreateInfo ic = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
                            .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = 1, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = u};
    VkImage i; CK(vkCreateImage(dev, &ic, 0, &i)); VkMemoryRequirements m; vkGetImageMemoryRequirements(dev, i, &m);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, m.size, memtype(m.memoryTypeBits, 0)};
    VkDeviceMemory mem; CK(vkAllocateMemory(dev, &ai, 0, &mem)); CK(vkBindImageMemory(dev, i, mem, 0)); return i;
}
static VkShaderModule module(const char *name, const char *ext) {
    static uint32_t code[65536]; char path[512]; snprintf(path, sizeof path, "%s/%s.%s.spv", SHADER_DIR, name, ext);
    FILE *f = fopen(path, "rb"); if (!f) { perror(path); exit(2); }
    size_t n = fread(code, 1, sizeof code, f); fclose(f);
    VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = n, .pCode = code};
    VkShaderModule m; CK(vkCreateShaderModule(dev, &ci, 0, &m)); return m;
}

// Pipeline state for d, restricted to the GPL parts in `parts` (all four for a monolithic pipeline). Objects are never
// destroyed: every case runs in its own short-lived process.
#define ALL_PARTS (VK_GRAPHICS_PIPELINE_LIBRARY_VERTEX_INPUT_INTERFACE_BIT_EXT | VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT | \
                   VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT | VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT)
static VkPipeline mkpipe_parts(const pdesc *d, VkGraphicsPipelineLibraryFlagsEXT parts, int library) {
    VkPipelineShaderStageCreateInfo st[4]; uint32_t ns = 0;
#define STAGE(bit, mod) st[ns++] = (VkPipelineShaderStageCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = bit, .module = mod, .pName = "main"}
    if (parts & VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT) {
        STAGE(VK_SHADER_STAGE_VERTEX_BIT, module(d->vert, "vert"));
        if (d->tese) {
            STAGE(VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, module("tess", "tesc"));
            STAGE(VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, module(d->tese, "tese"));
        }
    }
    if (parts & VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT) STAGE(VK_SHADER_STAGE_FRAGMENT_BIT, module(d->frag, "frag"));
    VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = d->tese ? VK_PRIMITIVE_TOPOLOGY_PATCH_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP};
    VkPipelineTessellationStateCreateInfo ts = {VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO, .patchControlPoints = 4};
    VkViewport vp = {0, 0, W, H, 0, 1}; VkRect2D sc = {{0, 0}, {W, H}};
    VkPipelineViewportStateCreateInfo vps = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, 0, 0, 1, &vp, 1, &sc};
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                                                 .cullMode = VK_CULL_MODE_NONE, .lineWidth = d->line};
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1};
    VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkPipelineColorBlendAttachmentState ba = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ba};
    VkGraphicsPipelineLibraryCreateInfoEXT gl = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT, 0, parts};
    VkFormat fmt = VK_FORMAT_R8G8B8A8_UNORM;
    VkPipelineRenderingCreateInfo ri = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, library ? (void *)&gl : 0,
                                        .colorAttachmentCount = 1, .pColorAttachmentFormats = &fmt};
    VkGraphicsPipelineCreateInfo ci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri,
                                       library ? VK_PIPELINE_CREATE_LIBRARY_BIT_KHR : 0, ns, st, .layout = layout};
    if (parts & VK_GRAPHICS_PIPELINE_LIBRARY_VERTEX_INPUT_INTERFACE_BIT_EXT) { ci.pVertexInputState = &vi; ci.pInputAssemblyState = &ia; }
    if (parts & VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT) {
        ci.pViewportState = &vps; ci.pRasterizationState = &rs; if (d->tese) ci.pTessellationState = &ts;
    }
    if (parts & VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT) { ci.pMultisampleState = &ms; ci.pDepthStencilState = &ds; }
    if (parts & VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT) { ci.pMultisampleState = &ms; ci.pColorBlendState = &cb; }
    VkPipeline p; CK(vkCreateGraphicsPipelines(dev, 0, 1, &ci, 0, &p)); return p;
}
static VkPipeline mkpipe(const pdesc *d) { return mkpipe_parts(d, ALL_PARTS, 0); }

// GPL fast link (no LINK_TIME_OPTIMIZATION): every pipeline made here shares the same fragment-shader and
// fragment-output libraries, so they share one FS shader object; the vertex-input and pre-rasterization parts are new.
static VkPipeline gplpipe(const pdesc *d) {
    static VkPipeline fs_lib, fo_lib;
    if (!fs_lib) {
        fs_lib = mkpipe_parts(d, VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT, 1);
        fo_lib = mkpipe_parts(d, VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT, 1);
    }
    VkPipeline libs[4] = {mkpipe_parts(d, VK_GRAPHICS_PIPELINE_LIBRARY_VERTEX_INPUT_INTERFACE_BIT_EXT, 1),
                          mkpipe_parts(d, VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT, 1), fs_lib, fo_lib};
    VkPipelineLibraryCreateInfoKHR li = {VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR, 0, 4, libs};
    VkGraphicsPipelineCreateInfo ci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &li, .layout = layout};
    VkPipeline p; CK(vkCreateGraphicsPipelines(dev, 0, 1, &ci, 0, &p)); return p;
}

static void img_barrier(VkCommandBuffer cb, VkImage i, VkImageLayout from, VkImageLayout to, VkAccessFlags sa, VkAccessFlags da,
                        VkPipelineStageFlags ss, VkPipelineStageFlags ds) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, sa, da, from, to, VK_QUEUE_FAMILY_IGNORED,
                              VK_QUEUE_FAMILY_IGNORED, i, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cb, ss, ds, 0, 0, 0, 0, 0, 1, &b);
}
static void begin_pass(VkCommandBuffer cb, int load) {
    VkRenderingAttachmentInfo at = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = view,
                                    .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                    .loadOp = load ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR,
                                    .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue.color.float32 = {BG / 255.f, BG / 255.f, BG / 255.f, 1}};
    VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {W, H}}, .layerCount = 1,
                          .colorAttachmentCount = 1, .pColorAttachments = &at};
    vkCmdBeginRendering(cb, &ri);
}
static void bindp(VkCommandBuffer cb, VkPipeline p) { vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p); }
static void bindset(VkCommandBuffer cb, VkDescriptorSet s) {
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &s, 0, 0);
}
static void draw_at(VkCommandBuffer cb, const pc_t *at) {   // one 4-vertex patch (or strip)
    vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof *at, at); vkCmdDraw(cb, 4, 1, 0, 0);
}

// ---- cases: each records into an open render pass (begun with a clear) and leaves one open ----
static void r_basic(VkCommandBuffer cb) { bindp(cb, mkpipe(&P_QUADS)); draw_at(cb, &MID); }

static void clear_rect(VkCommandBuffer cb) {   // between the two squares, top edge
    VkClearAttachment ca = {VK_IMAGE_ASPECT_COLOR_BIT, 0, .clearValue.color.float32 = {0.8f, 0.4f, 0.2f, 1}};
    VkClearRect cr = {{{28, 0}, {8, 8}}, 0, 1}; vkCmdClearAttachments(cb, 1, &ca, 1, &cr);
}
static void r_clear_attach(VkCommandBuffer cb) {
    bindp(cb, mkpipe(&P_QUADS)); draw_at(cb, &LEFT); clear_rect(cb); draw_at(cb, &RIGHT);
}
static void r_clear_rebind(VkCommandBuffer cb) {
    VkPipeline p = mkpipe(&P_QUADS); bindp(cb, p); draw_at(cb, &LEFT); clear_rect(cb); bindp(cb, p); draw_at(cb, &RIGHT);
}
// A full-image vkCmdClearColorImage clears through the load op and binds no pipeline, so it cannot show bug 1.
// A blit draws with a vk_meta pipeline: grey 16 x 16 scratch image, scaled into the 8 x 8 gap at the top.
static void r_blit(VkCommandBuffer cb) {
    bindp(cb, mkpipe(&P_QUADS)); draw_at(cb, &LEFT);
    vkCmdEndRendering(cb);
    img_barrier(cb, scratch, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkClearColorValue cv = {.float32 = {0.5f, 0.5f, 0.5f, 1}}; VkImageSubresourceRange sr = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cb, scratch, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cv, 1, &sr);
    img_barrier(cb, scratch, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    img_barrier(cb, img, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkImageBlit bl = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {16, 16, 1}},
                      {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{28, 0, 0}, {36, 8, 1}}};
    vkCmdBlitImage(cb, scratch, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl,
                   VK_FILTER_NEAREST);
    img_barrier(cb, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    begin_pass(cb, 1); draw_at(cb, &RIGHT);
}
static void r_gpl_vs_then_tess(VkCommandBuffer cb) {
    VkPipeline a = gplpipe(&P_PLAIN), b = gplpipe(&P_QUADS);
    bindp(cb, a); draw_at(cb, &LEFT); bindp(cb, b); draw_at(cb, &RIGHT);
}
static void r_gpl_tess_then_vs(VkCommandBuffer cb) {
    VkPipeline a = gplpipe(&P_QUADS), b = gplpipe(&P_PLAIN);
    bindp(cb, a); draw_at(cb, &LEFT); bindp(cb, b); draw_at(cb, &RIGHT);
}
static void r_gpl_vs_then_solo(VkCommandBuffer cb) {
    VkPipeline a = gplpipe(&P_PLAIN), b = gplpipe(&P_SOLO);
    bindp(cb, a); draw_at(cb, &LEFT); bindp(cb, b); draw_at(cb, &RIGHT);
}
static void r_gpl_tess(VkCommandBuffer cb) { bindp(cb, gplpipe(&P_QUADS)); draw_at(cb, &MID); }
static void r_mono_vs_then_tess(VkCommandBuffer cb) {
    VkPipeline a = mkpipe(&P_PLAIN), b = mkpipe(&P_QUADS);
    bindp(cb, a); draw_at(cb, &LEFT); bindp(cb, b); draw_at(cb, &RIGHT);
}
static void r_point_mode(VkCommandBuffer cb) { bindp(cb, mkpipe(&P_POINTS)); draw_at(cb, &GRID); }
static void r_isolines(VkCommandBuffer cb) { bindp(cb, mkpipe(&P_ISO)); draw_at(cb, &GRID); }
static void r_isolines_wide(VkCommandBuffer cb) { bindp(cb, mkpipe(&P_ISO3)); draw_at(cb, &GRID); }
static void r_ssbo_rebind(VkCommandBuffer cb) {
    bindp(cb, mkpipe(&P_SSBO)); bindset(cb, set_a); draw_at(cb, &LEFT); bindset(cb, set_b); draw_at(cb, &RIGHT);
}
static void r_ssbo_one(VkCommandBuffer cb) { bindp(cb, mkpipe(&P_SSBO)); bindset(cb, set_b); draw_at(cb, &MID); }

static const tcase CASES[] = {
    {"basic", 0, "one tessellated quad, 4 x 4 (harness check)", r_basic},
    {"clear_attach", 1, "quad, vkCmdClearAttachments, quad again without rebinding", r_clear_attach},
    {"blit", 1, "quad, end pass, vkCmdBlitImage into the target, new pass, quad without rebinding", r_blit},
    {"clear_rebind", 0, "as clear_attach, but the pipeline is bound again after the clear", r_clear_rebind},
    {"gpl_vs_then_tess", 2, "GPL fast link, shared FS: plain square, then a tess quad", r_gpl_vs_then_tess, NEED_GPL},
    {"gpl_tess_then_vs", 2, "GPL fast link, shared FS: tess quad, then a plain square", r_gpl_tess_then_vs, NEED_GPL},
    {"gpl_vs_then_solo", 2, "GPL fast link, shared FS, no tessellation: square (locs 0-3), square (loc 3 only)",
     r_gpl_vs_then_solo, NEED_GPL | NO_TESS},
    {"gpl_tess", 0, "one GPL fast-link tess quad", r_gpl_tess, NEED_GPL},
    {"mono_vs_then_tess", 0, "as gpl_vs_then_tess with monolithic pipelines (FS not shared)", r_mono_vs_then_tess},
    {"point_mode", 3, "quads in point mode, 25 points on pixel centres, no GS", r_point_mode},
    {"isolines_wide", 3, "4 isolines, lineWidth 3, no GS", r_isolines_wide, NEED_WIDE},
    {"isolines", 0, "4 isolines, lineWidth 1, no GS", r_isolines},
    {"ssbo_rebind", 4, "FS colour from a set-0 SSBO the TES also reads: set A, draw, set B, draw", r_ssbo_rebind},
    {"ssbo_one", 0, "FS colour from the set-0 SSBO, one draw with set B", r_ssbo_one},
};
enum { NCASES = sizeof CASES / sizeof CASES[0] };

static void write_ppm(const char *path, const uint8_t *rgb) {
    FILE *f = fopen(path, "wb"); if (!f) { perror(path); exit(2); }
    fprintf(f, "P6\n%d %d\n255\n", W, H); fwrite(rgb, 1, W * H * 3, f); fclose(f);
}
static int read_ppm(const char *path, uint8_t *rgb) {
    FILE *f = fopen(path, "rb"); int w, h, m; if (!f) return 0;
    int ok = fscanf(f, "P6 %d %d %d", &w, &h, &m) == 3 && w == W && h == H && m == 255 && fgetc(f) != EOF &&
             fread(rgb, 1, W * H * 3, f) == W * H * 3;
    fclose(f); return ok;
}
static int close3(const uint8_t *a, const uint8_t *b) {
    for (int k = 0; k < 3; k++) if (abs(a[k] - b[k]) > TOL) return 0;
    return 1;
}
static int near(const uint8_t *img3, int x, int y, const uint8_t *val) {   // val within one pixel of (x, y) in img3
    for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
        int xx = x + dx, yy = y + dy;
        if (xx >= 0 && yy >= 0 && xx < W && yy < H && close3(img3 + (yy * W + xx) * 3, val)) return 1;
    }
    return 0;
}
static int cover(const uint8_t *rgb) {
    int n = 0; for (int i = 0; i < W * H; i++) n += rgb[i * 3] != BG || rgb[i * 3 + 1] != BG || rgb[i * 3 + 2] != BG;
    return n;
}

static int has_ext(const char *name) {
    uint32_t n = 0; vkEnumerateDeviceExtensionProperties(pd, 0, &n, 0);
    VkExtensionProperties *e = calloc(n, sizeof *e); vkEnumerateDeviceExtensionProperties(pd, 0, &n, e);
    int found = 0; for (uint32_t i = 0; i < n; i++) found |= !strcmp(e[i].extensionName, name);
    free(e); return found;
}

// Runs in the child process. Returns the exit code: 0 PASS, 1 FAIL, 2 setup error, 3 SKIP.
static int run_case(const tcase *c, const char *refdir, int write_ref, int first) {
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app}; VkInstance inst;
    CK(vkCreateInstance(&ici, 0, &inst));
    uint32_t n = 1; VkResult er = vkEnumeratePhysicalDevices(inst, &n, &pd); if (er < 0 || !n) { fprintf(stderr, "ERROR no device\n"); return 2; }
    VkPhysicalDeviceProperties pr; vkGetPhysicalDeviceProperties(pd, &pr); vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT hgpl = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT};
    VkPhysicalDeviceFeatures2 have2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &hgpl};
    vkGetPhysicalDeviceFeatures2(pd, &have2); VkPhysicalDeviceFeatures have = have2.features;
    int have_gpl = hgpl.graphicsPipelineLibrary && has_ext(VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME) &&
                   has_ext(VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME);
    if (first) printf("device: %s, %s %s; tessellationShader %d, GPL %d, wideLines %d\n", pr.deviceName,
                      write_ref ? "writing references to" : "comparing with", refdir, have.tessellationShader, have_gpl, have.wideLines);
    const char *miss = !have.tessellationShader && !(c->needs & NO_TESS) ? "tessellationShader (panvk: PANVK_G52_TESSELLATION=1)"
                     : (c->needs & NEED_GPL) && !have_gpl ? "graphicsPipelineLibrary"
                     : (c->needs & NEED_WIDE) && !have.wideLines ? "wideLines" : 0;
    if (miss) { printf("%-18s SKIP  %s not exposed  (%s)\n", c->name, miss, c->what); return 3; }

    VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT fgpl = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT,
                                                               .graphicsPipelineLibrary = have_gpl};
    VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, have_gpl ? &fgpl : 0, .dynamicRendering = 1};
    VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f13,
                                    {.tessellationShader = have.tessellationShader, .wideLines = have.wideLines}};
    const char *exts[2] = {VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME, VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME};
    float prio = 1; VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio};
    VkDeviceCreateInfo di = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f2, 0, 1, &qi, .enabledExtensionCount = have_gpl ? 2 : 0,
                             .ppEnabledExtensionNames = exts};
    CK(vkCreateDevice(pd, &di, 0, &dev)); vkGetDeviceQueue(dev, 0, 0, &q);

    // set 0: one SSBO (TES + FS); sets A and B point at two copies with different colours, scale 1.0 in both
    VkDescriptorSetLayoutBinding sb = {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                                       VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT | VK_SHADER_STAGE_FRAGMENT_BIT};
    VkDescriptorSetLayoutCreateInfo sli = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &sb};
    VkDescriptorSetLayout sl; CK(vkCreateDescriptorSetLayout(dev, &sli, 0, &sl));
    VkPushConstantRange pcr = {VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pc_t)};
    VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &sl,
                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr};
    CK(vkCreatePipelineLayout(dev, &li, 0, &layout));
    VkDeviceSize align = pr.limits.minStorageBufferOffsetAlignment > 256 ? pr.limits.minStorageBufferOffsetAlignment : 256;
    void *smap; VkBuffer sbuf = mkbuf(2 * align, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &smap);
    const float A[8] = {0.9f, 0.15f, 0.15f, 1, 1, 1, 1, 1}, B[8] = {0.15f, 0.85f, 0.25f, 1, 1, 1, 1, 1};
    memcpy(smap, A, sizeof A); memcpy((char *)smap + align, B, sizeof B);
    VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
    VkDescriptorPoolCreateInfo pci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 2, .poolSizeCount = 1, .pPoolSizes = &ps};
    VkDescriptorPool dp; CK(vkCreateDescriptorPool(dev, &pci, 0, &dp));
    VkDescriptorSetLayout sls[2] = {sl, sl}; VkDescriptorSet sets[2];
    VkDescriptorSetAllocateInfo dai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, dp, 2, sls}; CK(vkAllocateDescriptorSets(dev, &dai, sets));
    set_a = sets[0]; set_b = sets[1];
    VkDescriptorBufferInfo bis[2] = {{sbuf, 0, 32}, {sbuf, align, 32}};
    VkWriteDescriptorSet wr[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, set_a, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 0, &bis[0]},
                                  {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, set_b, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 0, &bis[1]}};
    vkUpdateDescriptorSets(dev, 2, wr, 0, 0);

    rbuf = mkbuf(W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rmap);
    img = mkimg(W, H, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    scratch = mkimg(16, 16, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    VkImageViewCreateInfo vci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                 .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    CK(vkCreateImageView(dev, &vci, 0, &view));

    VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; VkCommandPool pool; CK(vkCreateCommandPool(dev, &pi, 0, &pool));
    VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; VkFence fence; CK(vkCreateFence(dev, &fci, 0, &fence));
    VkCommandBufferAllocateInfo ca = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    VkCommandBuffer cb; CK(vkAllocateCommandBuffers(dev, &ca, &cb));
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; CK(vkBeginCommandBuffer(cb, &bi));
    img_barrier(cb, img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    begin_pass(cb, 0);
    c->rec(cb);
    vkCmdEndRendering(cb);
    img_barrier(cb, img, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy rg = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {W, H, 1}};
    vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rbuf, 1, &rg);
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, 0, 0, 0);
    CK(vkEndCommandBuffer(cb));
    memset(rmap, 0x5a, W * H * 4);
    VkSubmitInfo su = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb};
    CK(vkQueueSubmit(q, 1, &su, fence)); CK(vkWaitForFences(dev, 1, &fence, 1, 60000000000ull));

    static uint8_t got[W * H * 3], ref[W * H * 3], diff[W * H * 3];
    for (int i = 0; i < W * H; i++) memcpy(got + i * 3, (uint8_t *)rmap + i * 4, 3);
    char path[512]; const char *outdir = write_ref ? refdir : "out";
    snprintf(path, sizeof path, "%s/%s.ppm", outdir, c->name); write_ppm(path, got);
    if (write_ref) { printf("%-18s wrote %s  cover %d  (%s)\n", c->name, path, cover(got), c->what); return 0; }
    snprintf(path, sizeof path, "%s/%s.ppm", refdir, c->name);
    if (!read_ppm(path, ref)) { printf("%-18s FAIL  no reference %s\n", c->name, path); return 1; }
    int exact = 0, edge = 0, bad = 0, fx = -1, fy = -1;
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        const uint8_t *g = got + (y * W + x) * 3, *r = ref + (y * W + x) * 3; uint8_t *d = diff + (y * W + x) * 3;
        d[0] = d[1] = d[2] = g[0] / 4 + g[1] / 4 + g[2] / 4;   // grey copy of the result
        if (close3(g, r)) exact++;
        else if (near(ref, x, y, g) && near(got, x, y, r)) { edge++; d[0] = 255; d[1] = 220; d[2] = 0; }
        else { if (!bad++) { fx = x; fy = y; } d[0] = 255; d[1] = d[2] = 0; }
    }
    int cg = cover(got), cr = cover(ref), cover_ok = abs(cg - cr) <= cr / 10 + 8, ok = !bad && cover_ok;
    char tag[16]; snprintf(tag, sizeof tag, c->bug ? "bug %d" : "control", c->bug);
    printf("%-18s %s  exact %4d  edge %3d  wrong %4d  cover %4d/%-4d  [%s] %s", c->name, ok ? "PASS" : "FAIL",
           exact, edge, bad, cg, cr, tag, c->what);
    if (bad) {
        const uint8_t *g = got + (fy * W + fx) * 3, *r = ref + (fy * W + fx) * 3;
        printf("\n                   first wrong pixel (%d,%d): got %d %d %d, want %d %d %d", fx, fy, g[0], g[1], g[2], r[0], r[1], r[2]);
    }
    if (!cover_ok) printf("\n                   covered pixel count differs by more than 10%%");
    printf("\n");
    if (!ok) { snprintf(path, sizeof path, "out/%s-diff.ppm", c->name); write_ppm(path, diff); }
    return !ok;
}

int main(int argc, char **argv) {
    const char *refdir = "ref"; int write_ref = 0, nsel = 0; const char *sel[64];
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--ref") && i + 1 < argc) { write_ref = 1; refdir = argv[++i]; }
        else if (nsel < 64) sel[nsel++] = argv[i];
    }
    mkdir(write_ref ? refdir : "out", 0755);
    int fails = 0, ran = 0, skipped = 0, first = 1;
    for (int ci = 0; ci < NCASES; ci++) {
        const tcase *c = &CASES[ci]; int want = !nsel;
        for (int i = 0; i < nsel; i++) want |= !strcmp(sel[i], c->name);
        if (!want) continue;
        fflush(stdout);
        pid_t pid = fork();
        if (pid < 0) { perror("fork"); return 2; }
        if (pid == 0) { alarm(120); int r = run_case(c, refdir, write_ref, first); fflush(stdout); _exit(r); }
        int st; waitpid(pid, &st, 0); first = 0;
        if (WIFEXITED(st) && WEXITSTATUS(st) == 3) { skipped++; continue; }
        ran++;
        if (WIFSIGNALED(st)) {
            printf("%-18s CRASH signal %d (%s)  [%s%.0d] %s\n", c->name, WTERMSIG(st), strsignal(WTERMSIG(st)),
                   c->bug ? "bug " : "control", c->bug, c->what);
            fails++;
        } else if (WEXITSTATUS(st) == 2) { printf("%-18s ERROR  setup failed (see above)\n", c->name); fails++; }
        else fails += WEXITSTATUS(st) != 0;
    }
    if (!ran && !skipped) { fprintf(stderr, "no case matched\n"); return 2; }
    if (!write_ref) printf("%d cases, %d failed or crashed, %d skipped\n", ran, fails, skipped);
    return fails ? 1 : skipped ? 3 : 0;
}
