// fp16 on the Mali-G52 through panvk (Vulkan): correctness and speed.
//   1. ops.spv: 20 fp16 operations on 262144 inputs (every fp16 bit pattern 4 times), checked on the CPU against
//      Vulkan's precision rules for 16-bit floats.
//   2. alu.spv / alu16.spv: FMA throughput, fp32 vec4 vs fp16 f16vec4 (the hardware has paired-fp16 FMA).
//   3. load.spv / load16.spv: read bandwidth, vec4 fp32 vs f16vec4 stored at 16 bits (math stays fp32; this one is
//      legal on every panvk because it needs only storageBuffer16BitAccess).
// If the driver does not report shaderFloat16, parts 1 and 2 still run: Mesa's SPIR-V reader only warns about the
// missing Float16 capability. That is out of spec and only a probe of the compiler + hardware.
// Exit 0 = everything inside the Vulkan precision rules. Run only through ../../panvk13 (ICD + NPU guard).
// Build: ./build.sh
#include <vulkan/vulkan.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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
static VkCommandPool pool;
static VkDescriptorPool dpool;

typedef struct {
    VkBuffer buf;
    VkDeviceMemory mem;
    void *map;
    VkDeviceSize size;
} hbuf;

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

static hbuf buffer(VkDeviceSize size)
{
    hbuf b = {.size = size};
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size,
                             .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
    CK(vkCreateBuffer(dev, &bi, NULL, &b.buf));
    VkMemoryRequirements r;
    vkGetBufferMemoryRequirements(dev, b.buf, &r);
    // Prefer cached host memory: the CPU reads every result back.
    VkMemoryPropertyFlags wants[] = {
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT};
    uint32_t type = UINT32_MAX;
    for (int w = 0; w < 2 && type == UINT32_MAX; w++)
        for (uint32_t i = 0; i < memprops.memoryTypeCount; i++)
            if ((r.memoryTypeBits & (1u << i)) && (memprops.memoryTypes[i].propertyFlags & wants[w]) == wants[w]) {
                type = i;
                break;
            }
    if (type == UINT32_MAX) {
        fprintf(stderr, "no host-visible memory type\n");
        exit(2);
    }
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = r.size, .memoryTypeIndex = type};
    CK(vkAllocateMemory(dev, &ai, NULL, &b.mem));
    CK(vkBindBufferMemory(dev, b.buf, b.mem, 0));
    CK(vkMapMemory(dev, b.mem, 0, VK_WHOLE_SIZE, 0, &b.map));
    return b;
}

static void free_buffer(hbuf *b)
{
    vkDestroyBuffer(dev, b->buf, NULL);
    vkFreeMemory(dev, b->mem, NULL);
}

typedef struct {
    VkPipeline pipe;
    VkPipelineLayout layout;
    VkDescriptorSetLayout dsl;
    VkDescriptorSet set;
    uint32_t pcsize;
} prog;

static prog program(const char *spv, hbuf **bufs, uint32_t nbufs, uint32_t pcsize)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", SHADER_DIR, spv);
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "missing %s (run ./build.sh)\n", path);
        exit(2);
    }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    rewind(f);
    uint32_t *code = malloc(len);
    if (fread(code, 1, len, f) != (size_t)len)
        exit(2);
    fclose(f);
    VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = len, .pCode = code};
    VkShaderModule mod;
    CK(vkCreateShaderModule(dev, &mi, NULL, &mod));
    free(code);

    prog p = {.pcsize = pcsize};
    VkDescriptorSetLayoutBinding b[8];
    for (uint32_t i = 0; i < nbufs; i++)
        b[i] = (VkDescriptorSetLayoutBinding){i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo dli = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = nbufs,
                                           .pBindings = b};
    CK(vkCreateDescriptorSetLayout(dev, &dli, NULL, &p.dsl));
    VkPushConstantRange pcr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, pcsize};
    VkPipelineLayoutCreateInfo pli = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                      .pSetLayouts = &p.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr};
    CK(vkCreatePipelineLayout(dev, &pli, NULL, &p.layout));
    VkComputePipelineCreateInfo ci = {
        VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = mod, .pName = "main"},
        .layout = p.layout};
    CK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &p.pipe));
    vkDestroyShaderModule(dev, mod, NULL);

    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dpool,
                                      .descriptorSetCount = 1, .pSetLayouts = &p.dsl};
    CK(vkAllocateDescriptorSets(dev, &ai, &p.set));
    VkDescriptorBufferInfo bi[8];
    VkWriteDescriptorSet w[8];
    for (uint32_t i = 0; i < nbufs; i++) {
        bi[i] = (VkDescriptorBufferInfo){bufs[i]->buf, 0, VK_WHOLE_SIZE};
        w[i] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = p.set, .dstBinding = i,
                                      .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                      .pBufferInfo = &bi[i]};
    }
    vkUpdateDescriptorSets(dev, nbufs, w, 0, NULL);
    return p;
}

// One dispatch, waited for; returns wall-clock seconds from submit to fence.
static double run(prog *p, uint32_t groups, const void *pc)
{
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
                                      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cb;
    CK(vkAllocateCommandBuffers(dev, &ai, &cb));
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                   .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CK(vkBeginCommandBuffer(cb, &bi));
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p->pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p->layout, 0, 1, &p->set, 0, NULL);
    vkCmdPushConstants(cb, p->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, p->pcsize, pc);
    vkCmdDispatch(cb, groups, 1, 1);
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                          .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0,
                         NULL);
    CK(vkEndCommandBuffer(cb));
    VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CK(vkCreateFence(dev, &fi, NULL, &fence));
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb};
    double t0 = now();
    CK(vkQueueSubmit(queue, 1, &si, fence));
    CK(vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX));
    double t = now() - t0;
    vkDestroyFence(dev, fence, NULL);
    vkFreeCommandBuffers(dev, pool, 1, &cb);
    return t;
}

/* ---------- fp16 helpers (CPU side; _Float16 converts with the A73/A53's own fcvt, round-to-nearest-even) ---------- */

static double h2d(uint16_t u)
{
    _Float16 h;
    memcpy(&h, &u, 2);
    return (double)h;
}

static uint16_t d2h(double d)
{
    _Float16 h = (_Float16)d;
    uint16_t u;
    memcpy(&u, &h, 2);
    return u;
}

static uint16_t d2h_rtz(double d)
{
    uint16_t u = d2h(d);
    if ((u & 0x7fff) >= 0x7c00 && !isnan(d) && !isinf(d))
        return (u & 0x8000) | 0x7bff;  // overflowed to inf: RTZ gives the largest finite value
    if (fabs(h2d(u)) > fabs(d) && (u & 0x7fff))
        u--;  // magnitude one step toward zero
    return u;
}

static int is_nan(uint16_t u) { return (u & 0x7c00) == 0x7c00 && (u & 0x3ff); }
static int is_sub(uint16_t u) { return (u & 0x7c00) == 0 && (u & 0x3ff); }
static int special(uint16_t u) { return (u & 0x7c00) == 0x7c00; }
static uint16_t ftz(uint16_t u) { return is_sub(u) ? (u & 0x8000) : u; }

// Distance in representable fp16 steps (+0 and -0 are the same point; NaN vs NaN = 0, NaN vs number = huge).
static int ulps(uint16_t a, uint16_t b)
{
    if (is_nan(a) || is_nan(b))
        return (is_nan(a) && is_nan(b)) ? 0 : 1 << 20;
    int oa = (a & 0x8000) ? -(int)(a & 0x7fff) : (int)(a & 0x7fff);
    int ob = (b & 0x8000) ? -(int)(b & 0x7fff) : (int)(b & 0x7fff);
    return abs(oa - ob);
}

static double ulp_at(double v)
{
    v = fabs(v);
    if (v < 6.103515625e-05)
        return 5.9604644775390625e-08;  // 2^-24, subnormal spacing
    int e;
    frexp(v, &e);
    return ldexp(1.0, e - 11);
}

enum { NOPS = 20 };
static const char *opname[NOPS] = {"add", "sub", "mul", "fma", "min", "max", "less-than", "negate", "abs",
                                   "fp32->fp16", "divide", "sqrt", "inversesqrt", "exp2", "log2", "floor", "fract",
                                   "clamp", "dot (f16vec2)", "f16vec4 mul+add"};
// Allowed error in fp16 steps (Vulkan spec, 16-bit precision table). -1 = special rule in check().
static const double tol[NOPS] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 3, 2, -1, -1, 0, 0, 0, -1, 0};

typedef struct {
    long checked, bad, flushed, special_bad, alt;
    double worst;
    int shown;
} stat;

// Candidate results for op k on inputs x, y, z (fp16 bit patterns) and f (fp32). Returns how many candidates;
// sets *skip when Vulkan sets no precision requirement for these inputs.
static int reference(int k, uint16_t x, uint16_t y, uint16_t z, float f, uint16_t cand[3], int *skip)
{
    double X = h2d(x), Y = h2d(y), Z = h2d(z);
    *skip = 0;
    switch (k) {
    case 0: cand[0] = d2h(X + Y); return 1;
    case 1: cand[0] = d2h(X - Y); return 1;
    case 2: cand[0] = d2h(X * Y); return 1;
    case 3: cand[0] = d2h(X * Y + Z); cand[1] = d2h(h2d(d2h(X * Y)) + Z); return 2;  // fused or separate
    case 4: cand[0] = d2h(fmin(X, Y)); if (X == 0 && Y == 0) { cand[1] = x; cand[2] = y; return 3; } return 1;
    case 5: cand[0] = d2h(fmax(X, Y)); if (X == 0 && Y == 0) { cand[1] = x; cand[2] = y; return 3; } return 1;
    case 6: cand[0] = d2h(X < Y ? 1.0 : 0.0); return 1;
    case 7: cand[0] = x ^ 0x8000; return 1;
    case 8: cand[0] = x & 0x7fff; return 1;
    case 9: cand[0] = d2h(f); cand[1] = d2h_rtz(f); return 2;  // rounding mode is not fixed without float controls
    case 10: *skip = !(fabs(Y) >= 0x1p-14 && fabs(Y) <= 0x1p14) || special(x); cand[0] = d2h(X / Y); return 1;
    case 11: *skip = special(x) || X == 0; cand[0] = d2h(sqrt(fabs(X))); return 1;
    case 12: *skip = special(x) || X == 0; cand[0] = d2h(1.0 / sqrt(fabs(X))); return 1;
    case 13: { double r = exp2(X); *skip = special(x) || r > 65504 || r < 0x1p-14; cand[0] = d2h(r); return 1; }
    case 14: *skip = special(x) || X == 0; cand[0] = d2h(log2(fabs(X))); return 1;
    case 15: cand[0] = d2h(floor(X)); return 1;
    case 16: *skip = special(x); cand[0] = d2h(X - floor(X)); return 1;
    case 17: cand[0] = d2h(fmin(fmax(X, -1.0), 1.0)); if (X == 0) { cand[1] = x; return 2; } return 1;
    case 18: cand[0] = d2h(X * Z + Y * X); cand[1] = d2h(X * h2d(d2h(Z + Y))); return 2;  // NIR may factor out x
    case 19: cand[0] = d2h(Y * Z + Z); cand[1] = d2h(h2d(d2h(Y * Z)) + Z); return 2;
    }
    return 0;
}

static double error_of(int k, uint16_t g, uint16_t x, uint16_t y, uint16_t z, float f, int *skip, int *nflush,
                       int *is_alt)
{
    uint16_t cand[3], cf[3];
    int n = reference(k, x, y, z, f, cand, skip);
    // The GPU may flush fp16 subnormal inputs and results to zero (Vulkan leaves fp16 denormals
    // implementation-defined unless the shader asks): try the flushed inputs too, and accept zero for a subnormal.
    int skip2, m = reference(k, ftz(x), ftz(y), ftz(z), f, cf, &skip2);
    double best = 1e30;
    *nflush = 0;
    *is_alt = 0;
    for (int i = 0; i < n; i++) {
        double e = ulps(g, cand[i]);
        if (e < best) best = e, *is_alt = (i == 1 && cand[0] != cand[1] && k != 4 && k != 5 && k != 17);
        if (is_sub(cand[i]) && (g & 0x7fff) == 0 && best > 0) best = 0, *nflush = 1;
    }
    for (int i = 0; i < m; i++) {
        double e = ulps(g, cf[i]);
        if (e < best) best = e, *nflush = 1;
        if (is_sub(cf[i]) && (g & 0x7fff) == 0 && best > 0) best = 0, *nflush = 1;
    }
    double X = h2d(x), Y = h2d(y), Z = h2d(z), G = h2d(g);
    if (k == 13 && best > 0) {  // exp2: 1 + 2|x| steps
        double lim = 1 + 2 * fabs(X);
        return best <= lim ? 0 : best - lim;
    }
    if (k == 14 && best > 0) {  // log2: 3 steps outside [0.5, 2], absolute error < 2^-7 inside
        double ax = fabs(X);
        if (ax >= 0.5 && ax <= 2.0)
            return fabs(G - log2(ax)) < 0x1p-7 ? 0 : best;
        return best <= 3 ? 0 : best - 3;
    }
    if (k == 18 && best > 0) {  // dot: each product and the sum may round once
        double bound = ulp_at(X * Z) + ulp_at(Y * X) + ulp_at(X * Z + Y * X);
        double err = fabs(G - (X * Z + Y * X));
        return err <= bound ? 0 : err / ulp_at(X * Z + Y * X);
    }
    return best;
}

/* ---------- part 1: correctness ---------- */

static int part_ops(void)
{
    const uint32_t n = 262144;
    hbuf A = buffer(n * 2), B = buffer(n * 2), C = buffer(n * 2), F = buffer(n * 4), O = buffer((size_t)NOPS * n * 2),
         W = buffer(n * 4);
    uint16_t *a = A.map, *b = B.map, *c = C.map;
    float *f = F.map;
    uint64_t s = 0x9e3779b97f4a7c15ull;
#define RND() (s ^= s << 13, s ^= s >> 7, s ^= s << 17, s)
    for (uint32_t i = 0; i < n; i++) {
        a[i] = (uint16_t)i;  // every fp16 pattern, 4 times
        for (int j = 0; j < 2; j++) {
            uint64_t r = RND();
            uint16_t v;
            if (r & 1)
                v = (uint16_t)(r >> 8);  // any bit pattern
            else  // a "normal" value: exponent -6..+6
                v = (uint16_t)(((r >> 8) & 0x8000) | ((uint16_t)(15 - 6 + (r >> 20) % 13) << 10) | ((r >> 32) & 0x3ff));
            if (j == 0) b[i] = v; else c[i] = v;
        }
        // fp32 inputs for the conversion: fp16 values nudged by 0, 1/4, 1/2 (ties), 3/4 of a step, or any float
        uint64_t r = RND();
        uint16_t h = (uint16_t)(r >> 16) & 0x7bff | ((r >> 40) & 0x8000);
        double base = h2d(h), step = ulp_at(base);
        switch (r % 5) {
        case 0: f[i] = base; break;
        case 1: f[i] = base + step * 0.25; break;
        case 2: f[i] = base + step * 0.5; break;
        case 3: f[i] = base + step * 0.75; break;
        default: { uint32_t u = (uint32_t)(r >> 32); memcpy(&f[i], &u, 4); if (!isfinite(f[i])) f[i] = 1.5f; }
        }
    }
    hbuf *bufs[] = {&A, &B, &C, &F, &O, &W};
    prog p = program("ops.spv", bufs, 6, 4);
    memset(O.map, 0xff, O.size);
    run(&p, n / 64, &n);

    uint16_t *o = O.map;
    stat st[NOPS] = {0};
    int failed = 0;
    for (int k = 0; k < NOPS; k++) {
        for (uint32_t i = 0; i < n; i++) {
            int skip, flushed, alt;
            uint16_t g = o[(size_t)k * n + i];
            double e = error_of(k, g, a[i], b[i], c[i], f[i], &skip, &flushed, &alt);
            if (skip)
                continue;
            int spec = special(a[i]) || special(b[i]) || special(c[i]);
            if (k == 9) spec = !isfinite(f[i]) || fabs(f[i]) > 65504;
            st[k].checked++;
            st[k].flushed += flushed;
            st[k].alt += alt && e == 0;
            double lim = tol[k] < 0 ? 0 : tol[k];
            if (e > lim) {
                if (spec) {  // inf/NaN inputs: no rule unless the shader asks for SignedZeroInfNanPreserve
                    st[k].special_bad++;
                    continue;
                }
                st[k].bad++;
                if (e > st[k].worst) st[k].worst = e;
                if (st[k].shown++ < 3)
                    fprintf(stderr, "  %s: x=%04x y=%04x z=%04x f=%a -> gpu %04x (%g), error %g steps\n", opname[k],
                            a[i], b[i], c[i], f[i], g, h2d(g), e);
            }
        }
    }
    long wbad = 0;
    for (uint32_t i = 0; i < n; i++) {
        double want = h2d(a[i]), got = ((float *)W.map)[i];
        if (!(want == got || (isnan(want) && isnan(got)) || (is_sub(a[i]) && got == 0)))
            wbad++;
    }
    printf("\n1. fp16 arithmetic, %u inputs (every fp16 value 4 times), Vulkan 16-bit precision rules\n", n);
    printf("   %-17s %8s %8s %8s %10s %s\n", "operation", "checked", "outside", "worst", "inf/NaN", "notes");
    for (int k = 0; k < NOPS; k++) {
        char note[160] = "";
        if (st[k].flushed) snprintf(note, sizeof note, "%ld matched only with subnormals flushed", st[k].flushed);
        static const char *altname[NOPS] = {[3] = "came out as separate mul + add (not fused)",
                                            [9] = "rounded toward zero",
                                            [18] = "came out as x*(y+z): the compiler factors without `precise`",
                                            [19] = "came out as separate mul + add (not fused)"};
        if (st[k].alt && altname[k])
            snprintf(note + strlen(note), sizeof note - strlen(note), "%s%ld %s", *note ? "; " : "", st[k].alt,
                     altname[k]);
        printf("   %-17s %8ld %8ld %8.1f %10ld %s\n", opname[k], st[k].checked, st[k].bad, st[k].worst,
               st[k].special_bad, note);
        failed += st[k].bad > 0;
    }
    printf("   fp16->fp32 conversion: %ld wrong of %u\n", wbad, n);
    failed += wbad > 0;
    printf("   result: %s\n", failed ? "FAIL" : "PASS (inf/NaN column is informational)");
    hbuf *all[] = {&A, &B, &C, &F, &O, &W};
    for (int i = 0; i < 6; i++) free_buffer(all[i]);
    return failed;
}

/* ---------- parts 2 and 3: speed ---------- */

static int cmpd(const void *a, const void *b) { double x = *(double *)a, y = *(double *)b; return (x > y) - (x < y); }

static double median_run(prog *p, uint32_t groups, const void *pc, int reps)
{
    double t[16];
    run(p, groups, pc);  // warm-up
    for (int i = 0; i < reps; i++) t[i] = run(p, groups, pc);
    qsort(t, reps, sizeof t[0], cmpd);
    return t[reps / 2];
}

static void part_alu(void)
{
    const uint32_t groups = 1024, threads = groups * 64;
    hbuf O = buffer(threads * 4);
    hbuf *bufs[] = {&O};
    prog p32 = program("alu.spv", bufs, 1, 12), p16 = program("alu16.spv", bufs, 1, 12);
    struct { uint32_t iters; float m, k; } pc = {64, 0.999f, 0.001f};
    while (run(&p32, groups, &pc) < 0.05 && pc.iters < (1u << 20)) pc.iters *= 2;  // ~50+ ms per dispatch
    double flop = (double)threads * pc.iters * 16 * 4 * 2;
    double t32 = median_run(&p32, groups, &pc, 5);
    float s32 = ((float *)O.map)[1];
    double t16 = median_run(&p16, groups, &pc, 5);
    float s16 = ((float *)O.map)[1];
    printf("\n2. FMA throughput (%u threads x %u steps x 16 vec4 FMAs)\n", threads, pc.iters);
    printf("   fp32 vec4    %7.2f ms  %6.2f GFLOPS   (result %g)\n", t32 * 1e3, flop / t32 * 1e-9, s32);
    printf("   fp16 f16vec4 %7.2f ms  %6.2f GFLOPS   (result %g)   fp16/fp32 speed %.2fx\n", t16 * 1e3,
           flop / t16 * 1e-9, s16, t32 / t16);
    free_buffer(&O);
}

static void part_load(void)
{
    const uint32_t groups = 1024, threads = groups * 64, per = 64, nvec = threads * per;  // 4M vec4
    hbuf I32 = buffer((size_t)nvec * 16), I16 = buffer((size_t)nvec * 8), O = buffer(threads * 4);
    float *v32 = I32.map;
    uint16_t *v16 = I16.map;
    for (size_t i = 0; i < (size_t)nvec * 4; i++) {
        float x = (float)((i * 2654435761u) % 1000) * 0.001f;
        v16[i] = d2h(x);
        v32[i] = (float)h2d(v16[i]);  // same values in both
    }
    hbuf *b32[] = {&I32, &O}, *b16[] = {&I16, &O};
    prog p32 = program("load.spv", b32, 2, 8), p16 = program("load16.spv", b16, 2, 8);
    struct { uint32_t per, stride; } pc = {per, threads};
    double t32 = median_run(&p32, groups, &pc, 7);
    double want = 0, got32 = 0, got16 = 0;
    for (uint32_t i = 0; i < threads; i++) got32 += ((float *)O.map)[i];
    double t16 = median_run(&p16, groups, &pc, 7);
    for (uint32_t i = 0; i < threads; i++) got16 += ((float *)O.map)[i];
    for (size_t i = 0; i < (size_t)nvec * 4; i++) want += v32[i];
    printf("\n3. Read bandwidth (%u vec4 values; math in fp32)\n", nvec);
    printf("   fp32 storage %7.2f ms  %5.2f GB/s   sum %.6g (CPU %.6g)\n", t32 * 1e3, nvec * 16.0 / t32 * 1e-9, got32,
           want);
    printf("   fp16 storage %7.2f ms  %5.2f GB/s   sum %.6g   same values in %.2fx less time\n", t16 * 1e3,
           nvec * 8.0 / t16 * 1e-9, got16, t32 / t16);
    free_buffer(&I32);
    free_buffer(&I16);
    free_buffer(&O);
}

int main(int argc, char **argv)
{
    int only = argc > 1 ? atoi(argv[1]) : 0;  // 1, 2 or 3 = run one part
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "fp16_test",
                             .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ii = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    VkInstance inst;
    CK(vkCreateInstance(&ii, NULL, &inst));
    uint32_t n = 8;
    VkPhysicalDevice pds[8];
    CK(vkEnumeratePhysicalDevices(inst, &n, pds));
    VkPhysicalDeviceProperties props;
    for (uint32_t i = 0; i < n; i++) {
        vkGetPhysicalDeviceProperties(pds[i], &props);
        if (strstr(props.deviceName, "Mali")) { pd = pds[i]; break; }
    }
    if (!pd) { fprintf(stderr, "no Mali device\n"); return 2; }
    vkGetPhysicalDeviceProperties(pd, &props);
    VkPhysicalDeviceDriverProperties drv = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceFloatControlsProperties fc = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FLOAT_CONTROLS_PROPERTIES, &drv};
    VkPhysicalDeviceProperties2 p2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &fc};
    vkGetPhysicalDeviceProperties2(pd, &p2);
    VkPhysicalDeviceVulkan11Features f11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    VkPhysicalDeviceVulkan12Features f12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &f11};
    VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f12};
    vkGetPhysicalDeviceFeatures2(pd, &f2);
    printf("%s, %s %s, Vulkan %u.%u.%u\n", props.deviceName, drv.driverName, drv.driverInfo,
           VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion),
           VK_API_VERSION_PATCH(props.apiVersion));
    printf("shaderFloat16 %u, shaderInt16 %u, storageBuffer16BitAccess %u; fp16 float controls: denorm preserve %u "
           "flush %u, RTE %u RTZ %u\n",
           f12.shaderFloat16, f2.features.shaderInt16, f11.storageBuffer16BitAccess, fc.shaderDenormPreserveFloat16,
           fc.shaderDenormFlushToZeroFloat16, fc.shaderRoundingModeRTEFloat16, fc.shaderRoundingModeRTZFloat16);
    if (!f11.storageBuffer16BitAccess) { fprintf(stderr, "no 16-bit storage\n"); return 2; }
    int probe = !f12.shaderFloat16;
    if (probe)
        printf("NOTE: the driver does not report shaderFloat16. Parts 1 and 2 run anyway (Mesa only warns about the "
               "Float16 capability): out of spec, a probe of the compiler and hardware only.\n");

    uint32_t nq = 4;
    VkQueueFamilyProperties qf[4];
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, qf);
    for (qfam = 0; qfam < nq && !(qf[qfam].queueFlags & VK_QUEUE_COMPUTE_BIT); qfam++) {}
    float prio = 1;
    VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = qfam,
                                  .queueCount = 1, .pQueuePriorities = &prio};
    VkPhysicalDeviceVulkan11Features e11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,
                                            .storageBuffer16BitAccess = VK_TRUE};
    VkPhysicalDeviceVulkan12Features e12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &e11,
                                            .shaderFloat16 = f12.shaderFloat16};
    VkPhysicalDeviceFeatures2 e2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &e12,
                                    .features = {.shaderInt16 = f2.features.shaderInt16}};
    VkDeviceCreateInfo di = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &e2, .queueCreateInfoCount = 1,
                             .pQueueCreateInfos = &qi};
    CK(vkCreateDevice(pd, &di, NULL, &dev));
    vkGetDeviceQueue(dev, qfam, 0, &queue);
    vkGetPhysicalDeviceMemoryProperties(pd, &memprops);
    VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = qfam};
    CK(vkCreateCommandPool(dev, &pi, NULL, &pool));
    VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 32};
    VkDescriptorPoolCreateInfo dpi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 8, .poolSizeCount = 1,
                                      .pPoolSizes = &ps};
    CK(vkCreateDescriptorPool(dev, &dpi, NULL, &dpool));

    int failed = 0;
    if (!only || only == 1) failed += part_ops();
    if (!only || only == 2) part_alu();
    if (!only || only == 3) part_load();
    printf("\n%s%s\n", failed ? "FAIL" : "PASS", probe ? " (probe: shaderFloat16 not reported)" : "");
    return failed ? 1 : 0;
}
