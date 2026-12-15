// Step 1 check for panvk geometry shaders (../../GEOMETRY-STEPS-0-1.md): does the software (compute) VS fetch
// vertex data and write its outputs in poly's layout?
//
// The driver hook (PANVK_DEBUG=sw_vs) runs PANVK_VS_VARIANT_SW before the normal draw and writes to the 64-bit
// address in the first 8 bytes of the push constants. Layout: slot = instance * vertex_count + position in the draw,
// 48 bytes per slot: gl_Position, location 0, location 1 (16 bytes per output, in slot order).
//
//   swvs_test          needs the hook. Exit 0 = all PASS, 1 = wrong data, 3 = nothing written (hook not active)
//   swvs_test --self   the VS itself writes the same data (needs vertexPipelineStoresAndAtomics, e.g. lavapipe):
//                      checks this program's expected values without the hook
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#define CK(x) do { VkResult r_ = (x); if (r_) { fprintf(stderr, "FAIL line %d: %s -> %d\n", __LINE__, #x, r_); exit(2); } } while (0)
#ifndef SHADER_DIR
#define SHADER_DIR "."
#endif
enum { NV = 64, NI = 32, CANARY = 0xcdcdcdcd, MAXOUT = 64 * 8 * 48 };
static VkPhysicalDevice pd; static VkDevice dev; static VkQueue q; static VkPhysicalDeviceMemoryProperties mp;
typedef struct { VkBuffer b; void *p; VkDeviceAddress a; } buf;
typedef struct { float f[3]; uint8_t un[4]; int16_t s[2]; } vtx;   // 20 bytes
typedef struct { float pos[4], o0[4]; uint32_t o1[4]; } outv;

static buf mkbuf(VkDeviceSize n, VkBufferUsageFlags u) {
    buf r; VkBufferCreateInfo ci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = u | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT};
    CK(vkCreateBuffer(dev, &ci, 0, &r.b)); VkMemoryRequirements m; vkGetBufferMemoryRequirements(dev, r.b, &m);
    uint32_t t = 0, want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    while (t < mp.memoryTypeCount && !((m.memoryTypeBits >> t & 1) && (mp.memoryTypes[t].propertyFlags & want) == want)) t++;
    if (t == mp.memoryTypeCount) { fprintf(stderr, "FAIL no host-coherent memory\n"); exit(2); }
    VkMemoryAllocateFlagsInfo fi = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &fi, m.size, t}; VkDeviceMemory mem;
    CK(vkAllocateMemory(dev, &ai, 0, &mem)); CK(vkBindBufferMemory(dev, r.b, mem, 0)); CK(vkMapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, &r.p));
    VkBufferDeviceAddressInfo bi = {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = r.b}; r.a = vkGetBufferDeviceAddress(dev, &bi);
    return r;
}
static VkPipeline mkpipe(VkPipelineLayout pl, VkShaderModule m, uint32_t div) {
    VkVertexInputBindingDescription bd[2] = {{0, sizeof(vtx), VK_VERTEX_INPUT_RATE_VERTEX}, {1, 4, VK_VERTEX_INPUT_RATE_INSTANCE}};
    VkVertexInputAttributeDescription ad[4] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R8G8B8A8_UNORM, 12},
                                              {2, 0, VK_FORMAT_R16G16_SINT, 16}, {3, 1, VK_FORMAT_R32_UINT, 0}};
    VkVertexInputBindingDivisorDescriptionEXT dd = {1, div};
    VkPipelineVertexInputDivisorStateCreateInfoEXT ds = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO_EXT, 0, 1, &dd};
    VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, &ds, 0, 2, bd, 4, ad};
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .rasterizerDiscardEnable = 1, .lineWidth = 1};
    VkPipelineShaderStageCreateInfo st = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = m, .pName = "main"};
    VkPipelineRenderingCreateInfo ri = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    VkGraphicsPipelineCreateInfo ci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri, 0, 1, &st, &vi, &ia, .pRasterizationState = &rs, .layout = pl};
    VkPipeline p; CK(vkCreateGraphicsPipelines(dev, 0, 1, &ci, 0, &p)); return p;
}
int main(int argc, char **argv) {
    int self = argc > 1 && !strcmp(argv[1], "--self");
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app}; VkInstance inst; CK(vkCreateInstance(&ici, 0, &inst));
    uint32_t n = 1; VkResult er = vkEnumeratePhysicalDevices(inst, &n, &pd); if (er < 0 || !n) { fprintf(stderr, "FAIL no device\n"); return 2; }
    VkPhysicalDeviceProperties pr; vkGetPhysicalDeviceProperties(pd, &pr); vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    printf("device: %s, mode: %s\n", pr.deviceName, self ? "self (VS writes)" : "driver hook");
    VkPhysicalDeviceVertexAttributeDivisorFeaturesEXT df = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_FEATURES_EXT};
    VkPhysicalDeviceFeatures2 have = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &df}; vkGetPhysicalDeviceFeatures2(pd, &have);
    if (!df.vertexAttributeInstanceRateDivisor) { fprintf(stderr, "FAIL no instance divisor support\n"); return 2; }
    if (self && !have.features.vertexPipelineStoresAndAtomics) { fprintf(stderr, "FAIL --self needs vertexPipelineStoresAndAtomics\n"); return 2; }
    df.pNext = 0;
    VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &df, .dynamicRendering = 1};
    VkPhysicalDeviceVulkan12Features f12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &f13, .bufferDeviceAddress = 1};
    VkPhysicalDeviceVulkan11Features f11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &f12, .shaderDrawParameters = 1};
    VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f11, {.vertexPipelineStoresAndAtomics = self}};
    float prio = 1; VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio};
    const char *ext[] = {VK_EXT_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME};
    VkDeviceCreateInfo di = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f2, 0, 1, &qi, .enabledExtensionCount = 1, .ppEnabledExtensionNames = ext};
    CK(vkCreateDevice(pd, &di, 0, &dev)); vkGetDeviceQueue(dev, 0, 0, &q);

    static uint32_t code[65536]; FILE *f = fopen(self ? SHADER_DIR "/swvs_self.spv" : SHADER_DIR "/swvs.spv", "rb");
    if (!f) { perror("shader"); return 2; } size_t cs = fread(code, 1, sizeof code, f); fclose(f);
    VkShaderModuleCreateInfo si = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = cs, .pCode = code}; VkShaderModule m; CK(vkCreateShaderModule(dev, &si, 0, &m));
    VkPushConstantRange pcr = {VK_SHADER_STAGE_VERTEX_BIT, 0, 24};
    VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr}; VkPipelineLayout pl; CK(vkCreatePipelineLayout(dev, &li, 0, &pl));
    buf vb = mkbuf(NV * sizeof(vtx), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT), ib = mkbuf(NI * 4, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT),
        xb = mkbuf(512, VK_BUFFER_USAGE_INDEX_BUFFER_BIT), ob = mkbuf(MAXOUT, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), inv = mkbuf(NV * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    vtx *v = vb.p; uint32_t *iv = ib.p;
    for (int i = 0; i < NV; i++) v[i] = (vtx){{i + .25f, -i * 2.f, i * .5f}, {i * 3, 255 - i, i ^ 0x55, 255}, {-i * 100 - 1, i * 321}};
    for (int i = 0; i < NI; i++) iv[i] = 0xa0000000u + i * 7;
    // distinct, out of order, and far above the vertex count of the draw
    static const uint32_t idx[12] = {40, 3, 17, 9, 55, 12, 4, 31, 22, 50, 6, 28};
    VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; VkCommandPool pool; CK(vkCreateCommandPool(dev, &pi, 0, &pool));
    VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; VkFence fence; CK(vkCreateFence(dev, &fci, 0, &fence));
    static const uint32_t divs[3] = {1, 3, 0}; int fails = 0, unwritten = 0, cases = 0;
    for (int d = 0; d < 3; d++) {
        if (!divs[d] && !df.vertexAttributeInstanceRateZeroDivisor) { printf("divisor 0: SKIP (not supported)\n"); continue; }
        VkPipeline pipe = mkpipe(pl, m, divs[d]);
        for (int isz = 0; isz <= 4; isz += 2) for (int based = 0; based < 2; based++) for (int ic = 1; ic <= 5; ic += 4) {
            const uint32_t nv = 12, first = based ? 4 : 0, binst = based ? 3 : 0; const int32_t voff = isz && based ? 5 : 0; // firstIndex = first when indexed
            memset(ob.p, 0xcd, MAXOUT); memset(inv.p, 0, NV * 4); memset(xb.p, 0xff, 512);
            uint32_t vid[12];
            for (uint32_t i = 0; i < nv; i++) {
                vid[i] = isz ? idx[i] + voff : first + i; ((uint32_t *)inv.p)[vid[i]] = i;
                if (isz == 2) ((uint16_t *)xb.p)[first + i] = idx[i]; else if (isz == 4) ((uint32_t *)xb.p)[first + i] = idx[i];
            }
            VkCommandBufferAllocateInfo ca = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1}; VkCommandBuffer cb; CK(vkAllocateCommandBuffers(dev, &ca, &cb));
            VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; CK(vkBeginCommandBuffer(cb, &bi));
            VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {16, 16}}, .layerCount = 1}; vkCmdBeginRendering(cb, &ri);
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
            VkBuffer vbs[2] = {vb.b, ib.b}; VkDeviceSize off[2] = {0, 0}; vkCmdBindVertexBuffers(cb, 0, 2, vbs, off);
            struct { uint64_t dst, inv; uint32_t nverts, pad; } pc = {ob.a, inv.a, nv, 0}; vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, 24, &pc);
            if (isz) { vkCmdBindIndexBuffer(cb, xb.b, 0, isz == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32); vkCmdDrawIndexed(cb, nv, ic, first, voff, binst); }
            else vkCmdDraw(cb, nv, ic, first, binst);
            vkCmdEndRendering(cb);
            VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, 0, 0, 0); CK(vkEndCommandBuffer(cb));
            VkSubmitInfo su = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb}; CK(vkQueueSubmit(q, 1, &su, fence));
            CK(vkWaitForFences(dev, 1, &fence, 1, 10000000000ull)); CK(vkResetFences(dev, 1, &fence)); cases++;
            const outv *o = ob.p; int bad = 0, touched = 0; char msg[256] = "";
            for (uint32_t w = 0; w < MAXOUT / 4; w++) touched |= ((uint32_t *)ob.p)[w] != CANARY;
            for (int in = 0; in < ic; in++) for (uint32_t i = 0; i < nv; i++) {
                const outv *g = &o[in * nv + i]; const vtx *e = &v[vid[i]]; const char *what = 0;
                uint32_t ei = iv[binst + (divs[d] ? in / divs[d] : 0)];
                uint32_t es = ((uint32_t)(int32_t)e->s[0] << 16) | (uint16_t)e->s[1];
                if (g->pos[0] != e->f[0] || g->pos[1] != e->f[1] || g->pos[2] != e->f[2] || g->pos[3] != 1.f) what = "float3 position";
                for (int c = 0; c < 4 && !what; c++) { float x = g->o0[c] - e->un[c] / 255.f; if (!(x < 1e-5f && x > -1e-5f)) what = "unorm8"; }
                if (!what && g->o1[0] != vid[i]) what = "gl_VertexIndex";
                if (!what && g->o1[1] != binst + in) what = "gl_InstanceIndex";
                if (!what && g->o1[2] != es) what = "sint16";
                if (!what && g->o1[3] != ei) what = "per-instance attribute";
                if (what && !bad++) snprintf(msg, sizeof msg, "first: instance %d vertex %u %s; got id %u inst %u s16 %08x attr %08x, want %u %u %08x %08x", in, i, what, g->o1[0], g->o1[1], g->o1[2], g->o1[3], vid[i], binst + in, es, ei);
            }
            for (uint32_t w = nv * ic * 12; w < MAXOUT / 4 && !bad; w++) if (((uint32_t *)ob.p)[w] != CANARY) { bad = 1; snprintf(msg, sizeof msg, "wrote past the end, word %u", w); }
            if (!touched) { unwritten++; snprintf(msg, sizeof msg, "nothing written"); }
            printf("index %-4s divisor %u instances %d base %-3s  %s  %s\n", isz ? isz == 2 ? "u16" : "u32" : "none", divs[d], ic, based ? "yes" : "no", bad ? "FAIL" : "PASS", msg); fails += !!bad;
        }
        vkDestroyPipeline(dev, pipe, 0);
    }
    printf("%d cases, %d failed%s\n", cases, fails, unwritten == cases ? " (nothing written at all: hook not active)" : "");
    return !fails ? 0 : unwritten == cases ? 3 : 1;
}
