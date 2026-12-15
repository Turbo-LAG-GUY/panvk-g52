// Vulkan 1.3 check for panvk on the Mali-G52.
// Creates a 1.3 device and runs real GPU work through the 1.2/1.3 core paths:
//   1. dynamic rendering + synchronization2 barriers + vkQueueSubmit2: draw a triangle, read it back, check every pixel
//   2. buffer device address compute shader, signalled through a timeline semaphore
//   3. timeline wait-before-signal: GPU waits on a value the host signals later
//   4. maintenance4 (vkGetDeviceBufferMemoryRequirements) and private data
// Prints the 1.3 / 1.2 core feature bits the driver reports. Exit 0 = all PASS.
// Run it only through ../panvk13 (sets the ICD and the NPU guard).
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef SHADER_DIR
#define SHADER_DIR "."
#endif

#define CK(x)                                                                    \
    do {                                                                         \
        VkResult r_ = (x);                                                       \
        if (r_ != VK_SUCCESS) {                                                  \
            fprintf(stderr, "FAIL %s:%d %s -> %d\n", __FILE__, __LINE__, #x, r_); \
            exit(2);                                                             \
        }                                                                        \
    } while (0)

static VkPhysicalDevice pd;
static VkDevice dev;
static VkQueue queue;
static uint32_t qfam;
static VkPhysicalDeviceMemoryProperties memprops;
static int failures;

static void result(const char *name, int ok, const char *detail)
{
    printf("%-44s %s%s%s\n", name, ok ? "PASS" : "FAIL", detail ? "  " : "", detail ? detail : "");
    if (!ok)
        failures++;
}

static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want)
{
    for (uint32_t i = 0; i < memprops.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (memprops.memoryTypes[i].propertyFlags & want) == want)
            return i;
    fprintf(stderr, "FAIL no memory type for bits %#x flags %#x\n", bits, want);
    exit(2);
}

static VkShaderModule shader(const char *name)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", SHADER_DIR, name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "FAIL cannot open %s\n", path);
        exit(2);
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint32_t *code = malloc(n);
    if (fread(code, 1, n, f) != (size_t)n)
        exit(2);
    fclose(f);
    VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = n, .pCode = code};
    VkShaderModule m;
    CK(vkCreateShaderModule(dev, &ci, NULL, &m));
    free(code);
    return m;
}

typedef struct {
    VkBuffer buf;
    VkDeviceMemory mem;
    void *map;
    VkDeviceAddress addr;
} hbuf;

static hbuf host_buffer(VkDeviceSize size, VkBufferUsageFlags usage, int bda)
{
    hbuf b = {0};
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage,
                             .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    CK(vkCreateBuffer(dev, &bi, NULL, &b.buf));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, b.buf, &req);
    VkMemoryAllocateFlagsInfo fi = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,
                                    .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = bda ? &fi : NULL,
                               .allocationSize = req.size,
                               .memoryTypeIndex = memtype(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                                                  VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    CK(vkAllocateMemory(dev, &ai, NULL, &b.mem));
    CK(vkBindBufferMemory(dev, b.buf, b.mem, 0));
    CK(vkMapMemory(dev, b.mem, 0, VK_WHOLE_SIZE, 0, &b.map));
    if (bda) {
        VkBufferDeviceAddressInfo ai2 = {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = b.buf};
        b.addr = vkGetBufferDeviceAddress(dev, &ai2);
    }
    return b;
}

static VkCommandBuffer new_cmd(VkCommandPool pool)
{
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
                                      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cb;
    CK(vkAllocateCommandBuffers(dev, &ai, &cb));
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                   .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CK(vkBeginCommandBuffer(cb, &bi));
    return cb;
}

static void image_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to,
                          VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds, VkAccessFlags2 da)
{
    VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = ss, .srcAccessMask = sa, .dstStageMask = ds, .dstAccessMask = da,
                               .oldLayout = from, .newLayout = to,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo di = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                           .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &di);
}

static void memory_barrier(VkCommandBuffer cb, VkPipelineStageFlags2 ss, VkAccessFlags2 sa,
                           VkPipelineStageFlags2 ds, VkAccessFlags2 da)
{
    VkMemoryBarrier2 b = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = ss, .srcAccessMask = sa,
                          .dstStageMask = ds, .dstAccessMask = da};
    VkDependencyInfo di = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &di);
}

// vkQueueSubmit2 with optional timeline wait / signal and optional fence
static void submit2(VkCommandBuffer cb, VkSemaphore tl, uint64_t wait_val, uint64_t signal_val, VkFence fence)
{
    VkCommandBufferSubmitInfo cbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = cb};
    VkSemaphoreSubmitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = tl, .value = wait_val,
                                .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkSemaphoreSubmitInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = tl, .value = signal_val,
                                .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkSubmitInfo2 s = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
                       .waitSemaphoreInfoCount = wait_val ? 1 : 0, .pWaitSemaphoreInfos = &wi,
                       .commandBufferInfoCount = 1, .pCommandBufferInfos = &cbi,
                       .signalSemaphoreInfoCount = signal_val ? 1 : 0, .pSignalSemaphoreInfos = &si};
    CK(vkQueueSubmit2(queue, 1, &s, fence));
}

#define FEAT(s, f) printf("  %-48s %s\n", #f, (s).f ? "yes" : "NO")

int main(void)
{
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "vk13_test",
                             .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    VkInstance inst;
    CK(vkCreateInstance(&ici, NULL, &inst));

    uint32_t n = 0;
    CK(vkEnumeratePhysicalDevices(inst, &n, NULL));
    if (n == 0) {
        fprintf(stderr, "FAIL no Vulkan device\n");
        return 2;
    }
    VkPhysicalDevice devs[8];
    if (n > 8)
        n = 8;
    CK(vkEnumeratePhysicalDevices(inst, &n, devs));
    pd = VK_NULL_HANDLE;
    VkPhysicalDeviceVulkan12Properties p12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES};
    VkPhysicalDeviceProperties2 props = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &p12};
    for (uint32_t i = 0; i < n && !pd; i++) {
        vkGetPhysicalDeviceProperties2(devs[i], &props);
        if (p12.driverID == VK_DRIVER_ID_MESA_PANVK)
            pd = devs[i];
    }
    if (!pd) {
        fprintf(stderr, "FAIL panvk device not found\n");
        return 2;
    }
    uint32_t v = props.properties.apiVersion;
    printf("device       %s\n", props.properties.deviceName);
    printf("driver       %s %s\n", p12.driverName, p12.driverInfo);
    printf("apiVersion   %u.%u.%u\n", VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v));
    printf("conformance  %u.%u.%u.%u\n\n", p12.conformanceVersion.major, p12.conformanceVersion.minor,
           p12.conformanceVersion.subminor, p12.conformanceVersion.patch);
    result("device reports Vulkan 1.3 or newer", v >= VK_API_VERSION_1_3, NULL);

    VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceVulkan12Features f12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .pNext = &f13};
    VkPhysicalDeviceVulkan11Features f11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, .pNext = &f12};
    VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f11};
    vkGetPhysicalDeviceFeatures2(pd, &f2);

    printf("\nVulkan 1.3 core features:\n");
    FEAT(f13, robustImageAccess);
    FEAT(f13, inlineUniformBlock);
    FEAT(f13, descriptorBindingInlineUniformBlockUpdateAfterBind);
    FEAT(f13, pipelineCreationCacheControl);
    FEAT(f13, privateData);
    FEAT(f13, shaderDemoteToHelperInvocation);
    FEAT(f13, shaderTerminateInvocation);
    FEAT(f13, subgroupSizeControl);
    FEAT(f13, computeFullSubgroups);
    FEAT(f13, synchronization2);
    FEAT(f13, textureCompressionASTC_HDR);
    FEAT(f13, shaderZeroInitializeWorkgroupMemory);
    FEAT(f13, dynamicRendering);
    FEAT(f13, shaderIntegerDotProduct);
    FEAT(f13, maintenance4);
    printf("Vulkan 1.2 features 1.3 requires:\n");
    FEAT(f12, timelineSemaphore);
    FEAT(f12, bufferDeviceAddress);
    FEAT(f12, vulkanMemoryModel);
    FEAT(f12, vulkanMemoryModelDeviceScope);
    FEAT(f12, imagelessFramebuffer);
    FEAT(f12, uniformBufferStandardLayout);
    FEAT(f12, shaderSubgroupExtendedTypes);
    FEAT(f12, separateDepthStencilLayouts);
    FEAT(f12, hostQueryReset);
    FEAT(f12, subgroupBroadcastDynamicId);
    FEAT(f11, multiview);
    printf("\n");

    // Every feature the Vulkan 1.3 spec makes mandatory (textureCompressionASTC_HDR is optional;
    // descriptorBindingInlineUniformBlockUpdateAfterBind only if descriptorIndexing is supported)
    int req_ok = f13.robustImageAccess && f13.inlineUniformBlock && f13.pipelineCreationCacheControl &&
                 f13.privateData && f13.shaderDemoteToHelperInvocation && f13.shaderTerminateInvocation &&
                 f13.subgroupSizeControl && f13.computeFullSubgroups && f13.synchronization2 &&
                 f13.shaderZeroInitializeWorkgroupMemory && f13.dynamicRendering &&
                 f13.shaderIntegerDotProduct && f13.maintenance4 &&
                 (!f12.descriptorIndexing || f13.descriptorBindingInlineUniformBlockUpdateAfterBind) &&
                 f12.timelineSemaphore && f12.bufferDeviceAddress && f12.vulkanMemoryModel &&
                 f12.vulkanMemoryModelDeviceScope && f12.imagelessFramebuffer &&
                 f12.uniformBufferStandardLayout && f12.shaderSubgroupExtendedTypes &&
                 f12.separateDepthStencilLayouts && f12.hostQueryReset && f12.subgroupBroadcastDynamicId &&
                 f11.multiview;
    result("all features Vulkan 1.3 requires reported", req_ok, NULL);
    if (!(f13.dynamicRendering && f13.synchronization2 && f13.maintenance4 && f13.privateData &&
          f12.timelineSemaphore && f12.bufferDeviceAddress)) {
        fprintf(stderr, "FAIL features needed by the GPU tests are missing\n");
        return 1;
    }

    vkGetPhysicalDeviceMemoryProperties(pd, &memprops);
    uint32_t nq = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, NULL);
    VkQueueFamilyProperties qp[8];
    if (nq > 8)
        nq = 8;
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, qp);
    qfam = UINT32_MAX;
    for (uint32_t i = 0; i < nq; i++)
        if ((qp[i].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) ==
            (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) {
            qfam = i;
            break;
        }
    if (qfam == UINT32_MAX) {
        fprintf(stderr, "FAIL no graphics+compute queue\n");
        return 2;
    }

    // Device with only the features the tests use
    VkPhysicalDeviceVulkan13Features e13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
                                            .dynamicRendering = VK_TRUE, .synchronization2 = VK_TRUE,
                                            .maintenance4 = VK_TRUE, .privateData = VK_TRUE};
    VkPhysicalDeviceVulkan12Features e12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .pNext = &e13,
                                            .timelineSemaphore = VK_TRUE, .bufferDeviceAddress = VK_TRUE};
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = qfam,
                                   .queueCount = 1, .pQueuePriorities = &prio};
    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &e12, .queueCreateInfoCount = 1,
                              .pQueueCreateInfos = &qci};
    CK(vkCreateDevice(pd, &dci, NULL, &dev));
    vkGetDeviceQueue(dev, qfam, 0, &queue);
    result("create device with 1.3 features enabled", 1, NULL);

    VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = qfam};
    VkCommandPool pool;
    CK(vkCreateCommandPool(dev, &pci, NULL, &pool));
    VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CK(vkCreateFence(dev, &fci, NULL, &fence));
    const uint64_t timeout = 5000000000ull;

    // ---- 1. dynamic rendering + synchronization2 + vkQueueSubmit2 ----
    {
        const uint32_t W = 64, H = 64;
        VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                                .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {W, H, 1}, .mipLevels = 1,
                                .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                                .tiling = VK_IMAGE_TILING_OPTIMAL,
                                .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
        VkImage img;
        CK(vkCreateImage(dev, &ii, NULL, &img));
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(dev, img, &req);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
                                   .memoryTypeIndex = memtype(req.memoryTypeBits, 0)};
        VkDeviceMemory imem;
        CK(vkAllocateMemory(dev, &ai, NULL, &imem));
        CK(vkBindImageMemory(dev, img, imem, 0));
        VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img,
                                    .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = ii.format,
                                    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        VkImageView view;
        CK(vkCreateImageView(dev, &vi, NULL, &view));
        hbuf rb = host_buffer(W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0);
        memset(rb.map, 0x55, W * H * 4);

        VkPushConstantRange pcr = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16};
        VkPipelineLayoutCreateInfo lci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                          .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr};
        VkPipelineLayout layout;
        CK(vkCreatePipelineLayout(dev, &lci, NULL, &layout));
        VkShaderModule vs = shader("tri.vert.spv"), fs = shader("tri.frag.spv");
        VkPipelineShaderStageCreateInfo st[2] = {
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
             .module = vs, .pName = "main"},
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
             .module = fs, .pName = "main"}};
        VkPipelineVertexInputStateCreateInfo vin = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                     .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
        VkViewport vp = {0, 0, (float)W, (float)H, 0, 1};
        VkRect2D sc = {{0, 0}, {W, H}};
        VkPipelineViewportStateCreateInfo vps = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                                                 .viewportCount = 1, .pViewports = &vp, .scissorCount = 1,
                                                 .pScissors = &sc};
        VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                                                     .polygonMode = VK_POLYGON_MODE_FILL,
                                                     .cullMode = VK_CULL_MODE_NONE,
                                                     .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
                                                     .lineWidth = 1.0f};
        VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                                   .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
        VkPipelineColorBlendAttachmentState cba = {.colorWriteMask = 0xf};
        VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                                  .attachmentCount = 1, .pAttachments = &cba};
        VkPipelineRenderingCreateInfo rci = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                             .colorAttachmentCount = 1,
                                             .pColorAttachmentFormats = &ii.format};
        VkGraphicsPipelineCreateInfo gci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &rci,
                                            .stageCount = 2, .pStages = st, .pVertexInputState = &vin,
                                            .pInputAssemblyState = &ia, .pViewportState = &vps,
                                            .pRasterizationState = &rs, .pMultisampleState = &ms,
                                            .pColorBlendState = &cb, .layout = layout,
                                            .renderPass = VK_NULL_HANDLE};
        VkPipeline pipe;
        CK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gci, NULL, &pipe));

        VkCommandBuffer cmd = new_cmd(pool);
        image_barrier(cmd, img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        VkRenderingAttachmentInfo att = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = view,
                                         .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                         .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                         .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                                         .clearValue.color.float32 = {0, 0, 1, 1}};
        VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {W, H}}, .layerCount = 1,
                              .colorAttachmentCount = 1, .pColorAttachments = &att};
        vkCmdBeginRendering(cmd, &ri);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        float red[4] = {1, 0, 0, 1};
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16, red);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRendering(cmd);
        image_barrier(cmd, img, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferImageCopy reg = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                                 .imageExtent = {W, H, 1}};
        vkCmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb.buf, 1, &reg);
        memory_barrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
        CK(vkEndCommandBuffer(cmd));
        submit2(cmd, VK_NULL_HANDLE, 0, 0, fence);
        CK(vkWaitForFences(dev, 1, &fence, VK_TRUE, timeout));
        CK(vkResetFences(dev, 1, &fence));

        // Triangle (0,0) (64,0) (0,64): pixel centres with x+y < 63 are inside; x+y = 63 lies on the edge
        const uint32_t *px = rb.map;
        const uint32_t RED = 0xff0000ffu, BLUE = 0xffff0000u; // RGBA8 little-endian
        uint32_t nred = 0, bad = 0, badexp = 0;
        for (uint32_t y = 0; y < H; y++)
            for (uint32_t x = 0; x < W; x++) {
                uint32_t c = px[y * W + x];
                if (c == RED)
                    nred++;
                else if (c != BLUE)
                    bad++;
                if (x + y < 63 && c != RED)
                    badexp++;
                if (x + y > 63 && c != BLUE)
                    badexp++;
            }
        char d[160];
        snprintf(d, sizeof d, "%u red / %u px, %u other colours, %u wrong side, px(2,2)=%08x px(61,61)=%08x",
                 nred, W * H, bad, badexp, px[2 * W + 2], px[61 * W + 61]);
        result("dynamic rendering + sync2 + submit2 draw", bad == 0 && badexp == 0 && nred >= 2016 && nred <= 2080,
               d);
    }

    // ---- 2. buffer device address compute, signalled on a timeline semaphore ----
    VkSemaphoreTypeCreateInfo sti = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
                                     .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE, .initialValue = 0};
    VkSemaphoreCreateInfo sci = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &sti};
    VkSemaphore tl;
    CK(vkCreateSemaphore(dev, &sci, NULL, &tl));
    {
        const uint32_t N = 100000;
        hbuf src = host_buffer(N * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 1);
        hbuf dst = host_buffer(N * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 1);
        uint32_t *s = src.map, *o = dst.map;
        for (uint32_t i = 0; i < N; i++) {
            s[i] = i * 2654435761u;
            o[i] = 0xdeadbeef;
        }
        struct {
            VkDeviceAddress src, dst;
            uint32_t n, pad;
        } pc = {src.addr, dst.addr, N, 0};
        VkPushConstantRange pcr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc};
        VkPipelineLayoutCreateInfo lci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                          .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr};
        VkPipelineLayout layout;
        CK(vkCreatePipelineLayout(dev, &lci, NULL, &layout));
        VkComputePipelineCreateInfo cci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                           .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                     .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                                                     .module = shader("bda.comp.spv"), .pName = "main"},
                                           .layout = layout};
        VkPipeline pipe;
        CK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cci, NULL, &pipe));
        VkCommandBuffer cmd = new_cmd(pool);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cmd, (N + 63) / 64, 1, 1);
        memory_barrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
        CK(vkEndCommandBuffer(cmd));
        submit2(cmd, tl, 0, 7, VK_NULL_HANDLE);
        VkSemaphoreWaitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &tl,
                                  .pValues = (uint64_t[]){7}};
        VkResult wr = vkWaitSemaphores(dev, &wi, timeout);
        uint64_t val = 0;
        CK(vkGetSemaphoreCounterValue(dev, tl, &val));
        uint32_t wrong = 0;
        for (uint32_t i = 0; i < N; i++)
            if (o[i] != s[i] * 3u + i)
                wrong++;
        char d[128];
        snprintf(d, sizeof d, "%u of %u values wrong, wait=%d, counter=%llu", wrong, N, wr,
                 (unsigned long long)val);
        result("buffer device address compute + timeline", wr == VK_SUCCESS && val == 7 && wrong == 0, d);
    }

    // ---- 3. timeline wait-before-signal: the GPU work waits for a value the host signals later ----
    {
        const uint32_t N = 4096;
        hbuf b = host_buffer(N * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0);
        memset(b.map, 0, N * 4);
        VkCommandBuffer cmd = new_cmd(pool);
        vkCmdFillBuffer(cmd, b.buf, 0, VK_WHOLE_SIZE, 0x13131313u);
        memory_barrier(cmd, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
        CK(vkEndCommandBuffer(cmd));
        submit2(cmd, tl, 8, 9, VK_NULL_HANDLE); // waits on 8, not signalled yet
        usleep(200000);
        uint64_t before = 0;
        CK(vkGetSemaphoreCounterValue(dev, tl, &before));
        int untouched = ((uint32_t *)b.map)[0] == 0;
        VkSemaphoreSignalInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, .semaphore = tl, .value = 8};
        CK(vkSignalSemaphore(dev, &si));
        VkSemaphoreWaitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &tl,
                                  .pValues = (uint64_t[]){9}};
        VkResult wr = vkWaitSemaphores(dev, &wi, timeout);
        uint32_t wrong = 0;
        for (uint32_t i = 0; i < N; i++)
            if (((uint32_t *)b.map)[i] != 0x13131313u)
                wrong++;
        char d[128];
        snprintf(d, sizeof d, "held until host signal: %s (counter %llu), wait=%d, %u wrong",
                 untouched && before == 7 ? "yes" : "NO", (unsigned long long)before, wr, wrong);
        result("timeline wait-before-signal", untouched && before == 7 && wr == VK_SUCCESS && wrong == 0, d);
    }

    // ---- 4. maintenance4 + private data ----
    {
        VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 65536,
                                 .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                 .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
        VkDeviceBufferMemoryRequirements dbr = {VK_STRUCTURE_TYPE_DEVICE_BUFFER_MEMORY_REQUIREMENTS,
                                                .pCreateInfo = &bi};
        VkMemoryRequirements2 r1 = {VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
        vkGetDeviceBufferMemoryRequirements(dev, &dbr, &r1);
        VkBuffer buf;
        CK(vkCreateBuffer(dev, &bi, NULL, &buf));
        VkMemoryRequirements r2;
        vkGetBufferMemoryRequirements(dev, buf, &r2);
        char d[128];
        snprintf(d, sizeof d, "size %llu/%llu align %llu/%llu bits %#x/%#x",
                 (unsigned long long)r1.memoryRequirements.size, (unsigned long long)r2.size,
                 (unsigned long long)r1.memoryRequirements.alignment, (unsigned long long)r2.alignment,
                 r1.memoryRequirements.memoryTypeBits, r2.memoryTypeBits);
        result("maintenance4 memory requirements match",
               r1.memoryRequirements.size == r2.size && r1.memoryRequirements.alignment == r2.alignment &&
                   r1.memoryRequirements.memoryTypeBits == r2.memoryTypeBits,
               d);

        VkPrivateDataSlotCreateInfo pi = {VK_STRUCTURE_TYPE_PRIVATE_DATA_SLOT_CREATE_INFO};
        VkPrivateDataSlot slot;
        CK(vkCreatePrivateDataSlot(dev, &pi, NULL, &slot));
        CK(vkSetPrivateData(dev, VK_OBJECT_TYPE_BUFFER, (uint64_t)buf, slot, 0x1234567890abcdefull));
        uint64_t got = 0;
        vkGetPrivateData(dev, VK_OBJECT_TYPE_BUFFER, (uint64_t)buf, slot, &got);
        result("private data round trip", got == 0x1234567890abcdefull, NULL);
    }

    CK(vkDeviceWaitIdle(dev));
    printf("\n%s: %d failure(s)\n", failures ? "FAIL" : "ALL PASS", failures);
    return failures ? 1 : 0;
}
