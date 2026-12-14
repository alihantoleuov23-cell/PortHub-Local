// Metal on Vulkan for PortHub's macOS runner: MTLDevice, buffers, heaps, textures, pipelines and encoders on Vulkan, with shaders translated by air2spv.
// The game's Metal objects (MTLDevice, buffers, textures, pipelines, encoders, CAMetalLayer drawables) are stand-in
// ObjC objects of our runtime whose hidden "ext" word points at the C++ state below. Shaders arrive as metallibs
// (AIR bitcode) and are translated to SPIR-V by air2spv. Binding model (fixed by the translator): set 0 = vertex,
// set 1 = fragment; buffer(i) -> binding i (storage buffer), texture(i) -> 32+i, sampler(i) -> 48+i.
#define VK_USE_PLATFORM_ANDROID_KHR 1
#include <android/native_window.h>
#include <vulkan/vulkan.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <malloc.h>
#include <atomic>
#include <deque>
#include <map>
#include <mutex>
#include <condition_variable>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include "../air2spv/air_converter.hpp"
extern "C" {
#include "m0.h"
#include "objc.h"
}

#define LOG(...) fprintf(stderr, "m0: mtl: " __VA_ARGS__)
#define ONCE(...) do { static int _o; if (!_o) { _o = 1; LOG(__VA_ARGS__); } } while (0)
#define VK(x) do { VkResult _r = (x); if (_r != VK_SUCCESS) { LOG("%s failed: %d (%s:%d)\n", #x, _r, __FILE__, __LINE__); abort(); } } while (0)

template <class T> static T *X(id o) { return o ? (T *)HDR(o)->ext : nullptr; }
static id mk(Cls *c, void *state) { id o = m0_alloc(c); HDR(o)->ext = state; return o; }
static uint64_t P(id o, const char *k, uint64_t def = 0) { return m0_bagv(o, k, def); }
static double PD(id o, const char *k, double def) { uint64_t d; memcpy(&d, &def, 8); uint64_t v = m0_bagv(o, k, d); double r; memcpy(&r, &v, 8); return r; }
static void SD(id o, const char *k, double v) { uint64_t u; memcpy(&u, &v, 8); m0_bagset(o, k, u); }
static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

// ===================================================================== Vulkan core
static VkInstance g_inst;
static VkPhysicalDevice g_pd;
static VkDevice g_dev;
static VkQueue g_queue;
static uint32_t g_qfam;
static uint32_t g_mt_host, g_mt_local, g_mt_read;
static std::mutex g_qlock;
static PFN_vkCmdPushDescriptorSetKHR p_push;
static PFN_vkCmdSetCullModeEXT p_cull;
static PFN_vkCmdSetFrontFaceEXT p_front;
static PFN_vkCmdSetPrimitiveTopologyEXT p_topo;
static PFN_vkCmdSetDepthTestEnableEXT p_dte;
static PFN_vkCmdSetDepthWriteEnableEXT p_dwe;
static PFN_vkCmdSetDepthCompareOpEXT p_dcmp;
static PFN_vkCmdSetStencilTestEnableEXT p_ste;
static PFN_vkCmdSetStencilOpEXT p_sop;

static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags avoid) {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want && !(mp.memoryTypes[i].propertyFlags & avoid)) return i;
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return ~0u;
}

static void make_dummies(void);
static void vk_init(void) {
    if (g_dev) return;
    VkApplicationInfo ai = { VK_STRUCTURE_TYPE_APPLICATION_INFO }; ai.apiVersion = VK_API_VERSION_1_1; ai.pApplicationName = "h2m0";
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO }; ici.pApplicationInfo = &ai;
    const char *iext[] = { "VK_KHR_surface", "VK_KHR_android_surface" };
    ici.enabledExtensionCount = 2; ici.ppEnabledExtensionNames = iext;
    if (vkCreateInstance(&ici, nullptr, &g_inst) != VK_SUCCESS) { ici.enabledExtensionCount = 0; VK(vkCreateInstance(&ici, nullptr, &g_inst)); }
    uint32_t n = 1; vkEnumeratePhysicalDevices(g_inst, &n, &g_pd);
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &nq, nullptr);
    std::vector<VkQueueFamilyProperties> qf(nq); vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &nq, qf.data());
    for (uint32_t i = 0; i < nq; i++) if (qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { g_qfam = i; break; }
    float prio = 1;
    VkDeviceQueueCreateInfo qci = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO }; qci.queueFamilyIndex = g_qfam; qci.queueCount = 1; qci.pQueuePriorities = &prio;
    VkPhysicalDeviceFeatures have; vkGetPhysicalDeviceFeatures(g_pd, &have);
    VkPhysicalDeviceFeatures f = {};
    f.samplerAnisotropy = have.samplerAnisotropy; f.textureCompressionBC = have.textureCompressionBC; f.fillModeNonSolid = have.fillModeNonSolid;
    f.depthClamp = have.depthClamp; f.depthBiasClamp = have.depthBiasClamp; f.independentBlend = have.independentBlend; f.dualSrcBlend = have.dualSrcBlend;
    f.imageCubeArray = have.imageCubeArray; f.fragmentStoresAndAtomics = have.fragmentStoresAndAtomics; f.shaderInt16 = have.shaderInt16;
    VkPhysicalDeviceExtendedDynamicStateFeaturesEXT eds = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT }; eds.extendedDynamicState = VK_TRUE;
    const char *dext[] = { "VK_KHR_push_descriptor", "VK_EXT_extended_dynamic_state", "VK_KHR_swapchain" };
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO }; dci.pNext = &eds;
    dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci; dci.pEnabledFeatures = &f;
    dci.enabledExtensionCount = 3; dci.ppEnabledExtensionNames = dext;
    VK(vkCreateDevice(g_pd, &dci, nullptr, &g_dev));
    vkGetDeviceQueue(g_dev, g_qfam, 0, &g_queue);
#define GP(v, n) v = (decltype(v))vkGetDeviceProcAddr(g_dev, n); if (!v) { LOG("missing %s\n", n); abort(); }
    GP(p_push, "vkCmdPushDescriptorSetKHR"); GP(p_cull, "vkCmdSetCullModeEXT"); GP(p_front, "vkCmdSetFrontFaceEXT");
    GP(p_topo, "vkCmdSetPrimitiveTopologyEXT"); GP(p_dte, "vkCmdSetDepthTestEnableEXT"); GP(p_dwe, "vkCmdSetDepthWriteEnableEXT");
    GP(p_dcmp, "vkCmdSetDepthCompareOpEXT"); GP(p_ste, "vkCmdSetStencilTestEnableEXT"); GP(p_sop, "vkCmdSetStencilOpEXT");
    g_mt_host = memtype(~0u, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
    g_mt_read = memtype(~0u, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, 0);
    VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(g_pd, &p);
    g_mt_local = memtype(~0u, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    LOG("Vulkan device %s, queue family %u, memtypes host %u local %u read %u\n", p.deviceName, g_qfam, g_mt_host, g_mt_local, g_mt_read);
    make_dummies();
}

// ---- memory: small allocations share 32 MB chunks (bump, never freed); big ones are dedicated
struct Chunk { VkDeviceMemory m; uint8_t *map; VkDeviceSize size, used; uint32_t type; };
static std::vector<Chunk> g_chunks;
static std::mutex g_memlock;
struct Mem { VkDeviceMemory m; VkDeviceSize off; uint8_t *map; bool own; };   // own: dedicated allocation (freed with the resource)
// MTLHeap: one VkDeviceMemory; resources made with ...offset: are bound inside it (the game's allocator picks offsets)
struct Heap { VkDeviceMemory m; VkDeviceSize size; uint32_t type; uint8_t *map; };
static thread_local Heap *t_place; static thread_local VkDeviceSize t_place_off;   // set around one resource creation
static thread_local VkMemoryRequirements *t_probe;                                  // make_tex: report requirements only
static uint64_t g_mem_total, g_mem_logged, g_placed;
extern "C" long long m0_found_data_bytes(void);
static uint64_t g_nh_buf, g_nh_buf_n, g_nh_tex, g_nh_tex_n;   // outside heaps: bytes / count
static Mem mem_alloc(VkMemoryRequirements r, uint32_t type) {
    if (Heap *h = t_place) {
        t_place = nullptr;
        VkDeviceSize o = t_place_off;
        if ((r.memoryTypeBits & (1u << h->type)) && o % r.alignment == 0 && o + r.size <= h->size) {
            g_placed += r.size;
            return { h->m, o, h->map ? h->map + o : nullptr, false };
        }
        ONCE("heap placement not possible (types %#x heap type %u, offset %llu align %llu, size %llu of %llu): separate memory\n",
             r.memoryTypeBits, h->type, (unsigned long long)o, (unsigned long long)r.alignment, (unsigned long long)r.size, (unsigned long long)h->size);
    }
    std::lock_guard<std::mutex> l(g_memlock);
    g_mem_total += r.size;
    if (g_mem_total - g_mem_logged >= (256ull << 20)) { g_mem_logged = g_mem_total; LOG("GPU memory allocated outside heaps: %llu MB (placed in heaps %llu MB); non-heap buffers %llu MB in %llu, textures %llu MB in %llu\n", (unsigned long long)(g_mem_total >> 20), (unsigned long long)(g_placed >> 20),
        (unsigned long long)(g_nh_buf >> 20), (unsigned long long)g_nh_buf_n, (unsigned long long)(g_nh_tex >> 20), (unsigned long long)g_nh_tex_n);
        struct mallinfo mi = mallinfo(); LOG("  malloc in use %zu MB, NSData made %lld MB\n", (size_t)mi.uordblks >> 20, m0_found_data_bytes() >> 20); }
    bool host = type == g_mt_host || type == g_mt_read;
    if (r.size >= (256u << 10)) {   // dedicated: can be freed when the resource is released
        VkMemoryAllocateInfo a = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO }; a.allocationSize = r.size; a.memoryTypeIndex = type;
        Mem m = {}; m.own = true; VK(vkAllocateMemory(g_dev, &a, nullptr, &m.m));
        if (host) VK(vkMapMemory(g_dev, m.m, 0, VK_WHOLE_SIZE, 0, (void **)&m.map));
        return m;
    }
    for (auto &c : g_chunks) {
        if (c.type != type) continue;
        VkDeviceSize o = (c.used + r.alignment - 1) / r.alignment * r.alignment;
        if (o + r.size <= c.size) { c.used = o + r.size; return { c.m, o, c.map ? c.map + o : nullptr, false }; }
    }
    Chunk c = {}; c.size = 32u << 20; c.type = type;
    VkMemoryAllocateInfo a = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO }; a.allocationSize = c.size; a.memoryTypeIndex = type;
    VK(vkAllocateMemory(g_dev, &a, nullptr, &c.m));
    if (host) VK(vkMapMemory(g_dev, c.m, 0, VK_WHOLE_SIZE, 0, (void **)&c.map));
    c.used = r.size; g_chunks.push_back(c);
    return { c.m, 0, c.map, false };
}

// ===================================================================== classes
static Cls *C_device, *C_buffer, *C_texture, *C_sampler, *C_library, *C_function, *C_pipeline, *C_dss, *C_queue, *C_cmdbuf,
    *C_renc, *C_benc, *C_cenc, *C_drawable, *C_heap, *C_fence, *C_arg, *C_vattr, *C_refl, *C_struct, *C_ptrtype, *C_mtlarray,
    *C_dummy, *C_cpipe, *C_member, *C_arrtype;
static id g_device;

// ===================================================================== dispatch_data_t
struct DData { uint64_t magic; const void *p; size_t n; };
static void *d_dispatch_data_create(const void *p, size_t n, void *q, void *destructor) {
    (void)q; (void)destructor;   // DEFAULT destructor: copy (the game frees its buffer afterwards)
    DData *d = (DData *)calloc(1, sizeof *d); d->magic = 0x44444154; void *c = malloc(n ? n : 1); memcpy(c, p, n); d->p = c; d->n = n;
    return d;
}

// ===================================================================== pixel formats
struct Fmt { VkFormat vk; uint32_t bytes, bw, bh; bool depth, stencil; VkComponentMapping sw; };
static Fmt fmt_of(uint64_t pf) {
    VkComponentMapping id = { VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY };
    Fmt f = { VK_FORMAT_UNDEFINED, 4, 1, 1, false, false, id };
    switch (pf) {
    case 1: f = { VK_FORMAT_R8_UNORM, 1, 1, 1, false, false, { VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_R } }; break;
    case 10: f.vk = VK_FORMAT_R8_UNORM; f.bytes = 1; break;
    case 11: f.vk = VK_FORMAT_R8_SRGB; f.bytes = 1; break;
    case 12: f.vk = VK_FORMAT_R8_SNORM; f.bytes = 1; break;
    case 13: f.vk = VK_FORMAT_R8_UINT; f.bytes = 1; break;
    case 14: f.vk = VK_FORMAT_R8_SINT; f.bytes = 1; break;
    case 20: f.vk = VK_FORMAT_R16_UNORM; f.bytes = 2; break;
    case 22: f.vk = VK_FORMAT_R16_SNORM; f.bytes = 2; break;
    case 23: f.vk = VK_FORMAT_R16_UINT; f.bytes = 2; break;
    case 24: f.vk = VK_FORMAT_R16_SINT; f.bytes = 2; break;
    case 25: f.vk = VK_FORMAT_R16_SFLOAT; f.bytes = 2; break;
    case 30: f.vk = VK_FORMAT_R8G8_UNORM; f.bytes = 2; break;
    case 31: f.vk = VK_FORMAT_R8G8_SRGB; f.bytes = 2; break;
    case 32: f.vk = VK_FORMAT_R8G8_SNORM; f.bytes = 2; break;
    case 33: f.vk = VK_FORMAT_R8G8_UINT; f.bytes = 2; break;
    case 34: f.vk = VK_FORMAT_R8G8_SINT; f.bytes = 2; break;
    case 40: f.vk = VK_FORMAT_R5G6B5_UNORM_PACK16; f.bytes = 2; break;
    case 53: f.vk = VK_FORMAT_R32_UINT; break;
    case 54: f.vk = VK_FORMAT_R32_SINT; break;
    case 55: f.vk = VK_FORMAT_R32_SFLOAT; break;
    case 60: f.vk = VK_FORMAT_R16G16_UNORM; break;
    case 62: f.vk = VK_FORMAT_R16G16_SNORM; break;
    case 63: f.vk = VK_FORMAT_R16G16_UINT; break;
    case 64: f.vk = VK_FORMAT_R16G16_SINT; break;
    case 65: f.vk = VK_FORMAT_R16G16_SFLOAT; break;
    case 70: f.vk = VK_FORMAT_R8G8B8A8_UNORM; break;
    case 71: f.vk = VK_FORMAT_R8G8B8A8_SRGB; break;
    case 72: f.vk = VK_FORMAT_R8G8B8A8_SNORM; break;
    case 73: f.vk = VK_FORMAT_R8G8B8A8_UINT; break;
    case 74: f.vk = VK_FORMAT_R8G8B8A8_SINT; break;
    case 80: f.vk = VK_FORMAT_B8G8R8A8_UNORM; break;
    case 81: f.vk = VK_FORMAT_B8G8R8A8_SRGB; break;
    case 90: f.vk = VK_FORMAT_A2B10G10R10_UNORM_PACK32; break;
    case 91: f.vk = VK_FORMAT_A2B10G10R10_UINT_PACK32; break;
    case 92: f.vk = VK_FORMAT_B10G11R11_UFLOAT_PACK32; break;
    case 93: f.vk = VK_FORMAT_E5B9G9R9_UFLOAT_PACK32; break;
    case 94: f.vk = VK_FORMAT_A2R10G10B10_UNORM_PACK32; break;
    case 103: f.vk = VK_FORMAT_R32G32_UINT; f.bytes = 8; break;
    case 104: f.vk = VK_FORMAT_R32G32_SINT; f.bytes = 8; break;
    case 105: f.vk = VK_FORMAT_R32G32_SFLOAT; f.bytes = 8; break;
    case 110: f.vk = VK_FORMAT_R16G16B16A16_UNORM; f.bytes = 8; break;
    case 112: f.vk = VK_FORMAT_R16G16B16A16_SNORM; f.bytes = 8; break;
    case 113: f.vk = VK_FORMAT_R16G16B16A16_UINT; f.bytes = 8; break;
    case 114: f.vk = VK_FORMAT_R16G16B16A16_SINT; f.bytes = 8; break;
    case 115: f.vk = VK_FORMAT_R16G16B16A16_SFLOAT; f.bytes = 8; break;
    case 123: f.vk = VK_FORMAT_R32G32B32A32_UINT; f.bytes = 16; break;
    case 124: f.vk = VK_FORMAT_R32G32B32A32_SINT; f.bytes = 16; break;
    case 125: f.vk = VK_FORMAT_R32G32B32A32_SFLOAT; f.bytes = 16; break;
    case 130: f = { VK_FORMAT_BC1_RGBA_UNORM_BLOCK, 8, 4, 4, false, false, id }; break;
    case 131: f = { VK_FORMAT_BC1_RGBA_SRGB_BLOCK, 8, 4, 4, false, false, id }; break;
    case 132: f = { VK_FORMAT_BC2_UNORM_BLOCK, 16, 4, 4, false, false, id }; break;
    case 133: f = { VK_FORMAT_BC2_SRGB_BLOCK, 16, 4, 4, false, false, id }; break;
    case 134: f = { VK_FORMAT_BC3_UNORM_BLOCK, 16, 4, 4, false, false, id }; break;
    case 135: f = { VK_FORMAT_BC3_SRGB_BLOCK, 16, 4, 4, false, false, id }; break;
    case 140: f = { VK_FORMAT_BC4_UNORM_BLOCK, 8, 4, 4, false, false, id }; break;
    case 141: f = { VK_FORMAT_BC4_SNORM_BLOCK, 8, 4, 4, false, false, id }; break;
    case 142: f = { VK_FORMAT_BC5_UNORM_BLOCK, 16, 4, 4, false, false, id }; break;
    case 143: f = { VK_FORMAT_BC5_SNORM_BLOCK, 16, 4, 4, false, false, id }; break;
    case 150: f = { VK_FORMAT_BC6H_SFLOAT_BLOCK, 16, 4, 4, false, false, id }; break;
    case 151: f = { VK_FORMAT_BC6H_UFLOAT_BLOCK, 16, 4, 4, false, false, id }; break;
    case 152: f = { VK_FORMAT_BC7_UNORM_BLOCK, 16, 4, 4, false, false, id }; break;
    case 153: f = { VK_FORMAT_BC7_SRGB_BLOCK, 16, 4, 4, false, false, id }; break;
    case 250: f = { VK_FORMAT_D16_UNORM, 2, 1, 1, true, false, id }; break;
    case 252: f = { VK_FORMAT_D32_SFLOAT, 4, 1, 1, true, false, id }; break;
    case 253: f = { VK_FORMAT_S8_UINT, 1, 1, 1, false, true, id }; break;
    case 255: f = { VK_FORMAT_D24_UNORM_S8_UINT, 4, 1, 1, true, true, id }; break;
    case 260: f = { VK_FORMAT_D32_SFLOAT_S8_UINT, 8, 1, 1, true, true, id }; break;
    case 552: case 554: f.vk = VK_FORMAT_A2R10G10B10_UNORM_PACK32; break;   // XR formats: closest 10-bit
    case 553: case 555: f.vk = VK_FORMAT_B8G8R8A8_SRGB; break;
    default: break;
    }
    return f;
}

// ===================================================================== resources
struct Buf { VkBuffer b; Mem m; VkDeviceSize len; uint64_t opts; };
static VkBuffer mkbuf(VkDeviceSize len, VkBufferUsageFlags use, uint32_t type, Mem *out) {
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO }; bi.size = len; bi.usage = use;
    VkBuffer b; VK(vkCreateBuffer(g_dev, &bi, nullptr, &b));
    VkMemoryRequirements r; vkGetBufferMemoryRequirements(g_dev, b, &r);
    *out = mem_alloc(r, type);
    VK(vkBindBufferMemory(g_dev, b, out->m, out->off));
    return b;
}

static id new_buffer(size_t len, uint64_t opts) {
    if (!t_place) { g_nh_buf += len; g_nh_buf_n++; if ((g_nh_buf_n & 1023) == 0) LOG("non-heap buffers: %llu, %llu MB; textures: %llu, %llu MB\n",
        (unsigned long long)g_nh_buf_n, (unsigned long long)(g_nh_buf >> 20), (unsigned long long)g_nh_tex_n, (unsigned long long)(g_nh_tex >> 20)); }
    Buf *s = new Buf(); s->len = len ? len : 4; s->opts = opts;
    s->b = mkbuf((s->len + 15) & ~15ull, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                 VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                 VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, g_mt_host, &s->m);
    return mk(C_buffer, s);
}

struct Tex {
    VkImage img; VkImageView view; Fmt f; uint64_t pf, type, w, h, d, mips, layers, samples, usage;
    VkImageAspectFlags aspect; Tex *root; uint32_t mip0, layer0;
    std::map<uint64_t, VkImageView> aviews;   // attachment views by (mip, layer)
    VkImageLayout rest;                        // layout between encoders
};
static VkImageViewType view_type(uint64_t t) {
    switch (t) { case 0: return VK_IMAGE_VIEW_TYPE_1D; case 1: return VK_IMAGE_VIEW_TYPE_1D_ARRAY; case 3: case 8: return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    case 5: return VK_IMAGE_VIEW_TYPE_CUBE; case 6: return VK_IMAGE_VIEW_TYPE_CUBE_ARRAY; case 7: return VK_IMAGE_VIEW_TYPE_3D; default: return VK_IMAGE_VIEW_TYPE_2D; }
}
static VkImageView mkview(Tex *t, VkImageViewType vt, VkFormat f, VkImageAspectFlags asp, uint32_t mip0, uint32_t nmip, uint32_t l0, uint32_t nl, VkComponentMapping sw) {
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO }; vi.image = t->img; vi.viewType = vt; vi.format = f; vi.components = sw;
    vi.subresourceRange = { asp, mip0, nmip, l0, nl };
    VkImageView v; VK(vkCreateImageView(g_dev, &vi, nullptr, &v)); return v;
}

// ---- one-shot setup commands (initial layouts), submitted ahead of the next commit
static std::mutex g_initlock;
static VkCommandPool g_initpool;
static VkCommandBuffer g_initcb;
static void init_cb_begin(void) {   // g_initlock held
    if (!g_initpool) {
        VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO }; pi.queueFamilyIndex = g_qfam;
        pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        VK(vkCreateCommandPool(g_dev, &pi, nullptr, &g_initpool));
    }
    if (g_initcb) return;
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO }; ai.commandPool = g_initpool; ai.commandBufferCount = 1;
    VK(vkAllocateCommandBuffers(g_dev, &ai, &g_initcb));
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO }; bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK(vkBeginCommandBuffer(g_initcb, &bi));
}
static void barrier_img(VkCommandBuffer cb, VkImage img, VkImageAspectFlags asp, VkImageLayout from, VkImageLayout to, uint32_t mip0 = 0, uint32_t nmip = VK_REMAINING_MIP_LEVELS,
                        uint32_t l0 = 0, uint32_t nl = VK_REMAINING_ARRAY_LAYERS) {
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = from; b.newLayout = to; b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img; b.subresourceRange = { asp, mip0, nmip, l0, nl };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}
static void barrier_all(VkCommandBuffer cb) {
    VkMemoryBarrier m = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    m.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; m.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &m, 0, nullptr, 0, nullptr);
}

static Tex *make_tex(uint64_t pf, uint64_t type, uint64_t w, uint64_t h, uint64_t d, uint64_t mips, uint64_t layers, uint64_t samples, uint64_t usage) {
    Tex *t = new Tex();
    t->f = fmt_of(pf); t->pf = pf; t->type = type; t->w = w ? w : 1; t->h = h ? h : 1; t->d = d ? d : 1; t->mips = mips ? mips : 1;
    t->layers = (layers ? layers : 1) * (type == 5 || type == 6 ? 6 : 1); t->samples = samples ? samples : 1; t->usage = usage; t->root = t;
    if (t->f.vk == VK_FORMAT_UNDEFINED) { LOG("unsupported pixel format %llu, using RGBA8\n", (unsigned long long)pf); t->f = fmt_of(70); }
    t->aspect = t->f.depth || t->f.stencil ? ((t->f.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) | (t->f.stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0)) : VK_IMAGE_ASPECT_COLOR_BIT;
    bool ds = t->f.depth || t->f.stencil;
    bool compressed = t->f.bw > 1;
    VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ii.imageType = type == 7 ? VK_IMAGE_TYPE_3D : (type <= 1 ? VK_IMAGE_TYPE_1D : VK_IMAGE_TYPE_2D);
    ii.format = t->f.vk; ii.extent = { (uint32_t)t->w, (uint32_t)(type <= 1 ? 1 : t->h), (uint32_t)(type == 7 ? t->d : 1) };
    ii.mipLevels = (uint32_t)t->mips; ii.arrayLayers = (uint32_t)(type == 7 ? 1 : t->layers);
    ii.samples = (VkSampleCountFlagBits)t->samples; ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!compressed && ((usage & 4) || ds)) ii.usage |= ds ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (!compressed && !ds && (usage & 2)) ii.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    if (type == 5 || type == 6) ii.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    if (usage & 0x10) ii.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    if (t->samples > 1) ii.usage &= ~(VK_IMAGE_USAGE_STORAGE_BIT);
    VkResult r = vkCreateImage(g_dev, &ii, nullptr, &t->img);
    if (r != VK_SUCCESS) { LOG("vkCreateImage %llux%llu fmt %llu usage %#llx failed %d\n", (unsigned long long)w, (unsigned long long)h, (unsigned long long)pf, (unsigned long long)usage, r); abort(); }
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(g_dev, t->img, &mr);
    if (t_probe) { *t_probe = mr; vkDestroyImage(g_dev, t->img, nullptr); delete t; return nullptr; }
    if (!t_place) { g_nh_tex += mr.size; g_nh_tex_n++; if (mr.size >= (8u << 20)) LOG("non-heap texture %llux%llu fmt %llu usage %#llx: %llu MB\n",
        (unsigned long long)w, (unsigned long long)h, (unsigned long long)pf, (unsigned long long)usage, (unsigned long long)(mr.size >> 20)); }
    Mem m = mem_alloc(mr, g_mt_local);
    VK(vkBindImageMemory(g_dev, t->img, m.m, m.off));
    VkImageAspectFlags va = ds ? (t->f.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_STENCIL_BIT) : VK_IMAGE_ASPECT_COLOR_BIT;
    t->view = mkview(t, view_type(type), t->f.vk, va, 0, (uint32_t)t->mips, 0, ii.arrayLayers, t->f.sw);
    t->rest = ds ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    std::lock_guard<std::mutex> l(g_initlock);
    init_cb_begin();
    barrier_img(g_initcb, t->img, t->aspect, VK_IMAGE_LAYOUT_UNDEFINED, t->rest);
    return t;
}
static id tex_from_desc(id desc) {
    uint64_t usage = P(desc, "usage", 1);
    Tex *t = make_tex(P(desc, "pixelFormat", 70), P(desc, "textureType", 2), P(desc, "width", 1), P(desc, "height", 1), P(desc, "depth", 1),
                      P(desc, "mipmapLevelCount", 1), P(desc, "arrayLength", 1), P(desc, "sampleCount", 1), usage);
    return mk(C_texture, t);
}
static VkImageView attach_view(Tex *t, uint64_t mip, uint64_t layer) {
    uint64_t key = (mip << 32) | layer;
    auto it = t->aviews.find(key);
    if (it != t->aviews.end()) return it->second;
    VkComponentMapping idm = {};
    VkImageView v = mkview(t->root, VK_IMAGE_VIEW_TYPE_2D, t->f.vk, t->aspect, (uint32_t)(t->mip0 + mip), 1, (uint32_t)(t->layer0 + layer), 1, idm);
    t->aviews[key] = v;
    return v;
}

// ---- dummies for unbound slots
static id g_dummy_tex[8], g_dummy_buf;
static VkSampler g_dummy_samp;

// ===================================================================== samplers / depth-stencil
struct Samp { VkSampler s; };
static VkSamplerAddressMode addr(uint64_t m) {
    switch (m) { case 1: return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE; case 2: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case 3: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT; case 4: case 5: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER; default: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; }
}
static VkSampler mksampler(id d) {
    VkSamplerCreateInfo si = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    si.minFilter = P(d, "minFilter") ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    si.magFilter = P(d, "magFilter") ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    uint64_t mf = P(d, "mipFilter");
    si.mipmapMode = mf == 2 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = addr(P(d, "sAddressMode")); si.addressModeV = addr(P(d, "tAddressMode")); si.addressModeW = addr(P(d, "rAddressMode"));
    uint64_t an = P(d, "maxAnisotropy", 1);
    si.anisotropyEnable = an > 1; si.maxAnisotropy = (float)(an > 16 ? 16 : an);
    si.minLod = (float)PD(d, "lodMinClamp", 0); si.maxLod = mf ? (float)PD(d, "lodMaxClamp", 1000.0) : 0.25f;
    si.borderColor = P(d, "borderColor") == 2 ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE : P(d, "borderColor") == 1 ? VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    si.unnormalizedCoordinates = P(d, "normalizedCoordinates", 1) ? VK_FALSE : VK_TRUE;
    VkSampler s; VK(vkCreateSampler(g_dev, &si, nullptr, &s)); return s;
}
struct StencilFace { VkStencilOp fail, dfail, pass; VkCompareOp cmp; uint32_t rmask, wmask; bool active; };
struct DSS { VkCompareOp dcmp; bool dwrite; StencilFace front, back; };
static StencilFace stencil_face(id s) {
    StencilFace f = { VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS, 0xff, 0xff, false };
    if (!s) return f;
    f.fail = (VkStencilOp)P(s, "stencilFailureOperation"); f.dfail = (VkStencilOp)P(s, "depthFailureOperation");
    f.pass = (VkStencilOp)P(s, "depthStencilPassOperation"); f.cmp = (VkCompareOp)P(s, "stencilCompareFunction", 7);
    f.rmask = (uint32_t)P(s, "readMask", 0xffffffff); f.wmask = (uint32_t)P(s, "writeMask", 0xffffffff);
    f.active = f.fail || f.dfail || f.pass || f.cmp != VK_COMPARE_OP_ALWAYS;
    return f;
}

// ===================================================================== libraries / functions / reflection
struct Func {
    std::string name; int stage; std::vector<uint32_t> spv; std::vector<air2spv::Binding> binds;
    std::vector<air2spv::Arg> args; std::vector<air2spv::Attr> attrs; VkShaderModule mod; id vattrs;
};
struct Lib { std::map<std::string, Func *> funcs; };
static std::mutex g_liblock;
static std::unordered_map<uint64_t, Lib *> g_libcache;
static uint64_t fnv(const void *p, size_t n) { uint64_t h = 1469598103934665603ull; for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)p)[i]) * 1099511628211ull; return h; }

static uint64_t data_type(const std::string &tn) {   // MTLDataType of a scalar/vector type name
    struct { const char *n; uint64_t base; } t[] = { { "float", 3 }, { "half", 16 }, { "int", 29 }, { "uint", 33 }, { "short", 37 }, { "ushort", 41 },
                                                     { "char", 45 }, { "uchar", 49 }, { "bool", 53 } };
    for (auto &e : t) {
        size_t l = strlen(e.n);
        if (!tn.compare(0, l, e.n) && (tn.size() == l || (tn[l] >= '2' && tn[l] <= '4' && tn.size() == l + 1)))
            return e.base + (tn.size() == l ? 0 : tn[l] - '1');
    }
    if (!tn.compare(0, 5, "float") && tn.size() == 8 && tn[6] == 'x') return 7 + (tn[5] - '2') * 3 + (tn[7] - '2');
    return 1;   // struct
}
static uint64_t tex_type_of(const std::string &tn) {
    if (!tn.compare(0, 15, "texture2d_array")) return 3;
    if (!tn.compare(0, 9, "texture1d")) return 0;
    if (!tn.compare(0, 9, "texture3d")) return 7;
    if (!tn.compare(0, 11, "texturecube")) return 5;
    return 2;
}

static Lib *load_library(const uint8_t *p, size_t n) {
    uint64_t h = fnv(p, n);
    std::lock_guard<std::mutex> l(g_liblock);
    auto it = g_libcache.find(h);
    if (it != g_libcache.end()) return it->second;
    std::vector<std::pair<const uint8_t *, size_t>> mods;
    if (!air2spv::split_metallib(p, n, mods) || mods.empty()) { LOG("newLibraryWithData: no AIR modules in %zu bytes\n", n); return nullptr; }
    Lib *lib = new Lib();
    double t0 = now_s();
    for (auto &m : mods) {
        air2spv::Result r = air2spv::convert(m.first, m.second);
        if (!r.ok) { LOG("shader translation failed: %s\n", r.error.c_str()); continue; }
        Func *f = new Func();
        f->name = r.entry; f->stage = r.stage; f->spv = std::move(r.spirv); f->binds = r.bindings; f->args = r.args; f->attrs = r.attrs;
        VkShaderModuleCreateInfo si = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO }; si.codeSize = f->spv.size() * 4; si.pCode = f->spv.data();
        VK(vkCreateShaderModule(g_dev, &si, nullptr, &f->mod));
        lib->funcs[f->name] = f;
    }
    static double total; static int nlibs; total += now_s() - t0; nlibs++;
    if (getenv("H2_MTL_VERBOSE") || (nlibs % 20) == 0) LOG("%d libraries translated, %.0f ms total\n", nlibs, total * 1000);
    g_libcache[h] = lib;
    return lib;
}

// MTLArgument / MTLVertexAttribute stand-ins: plain bag objects whose properties are preset.
static id mkarg(const air2spv::Arg &a) {
    id o = m0_alloc(C_arg);
    m0_bagset(o, "name", (uint64_t)(uintptr_t)m0_str(a.name.c_str()));
    m0_bagset(o, "type", a.kind == 0 ? 0 : a.kind == 1 ? 2 : 3);   // MTLArgumentTypeBuffer / Texture / Sampler
    m0_bagset(o, "index", (uint64_t)a.index);
    m0_bagset(o, "isActive", 1); m0_bagset(o, "active", 1);
    m0_bagset(o, "access", (uint64_t)a.access);
    m0_bagset(o, "arrayLength", 1);
    if (a.kind == 0) {
        uint64_t dt = data_type(a.type_name);
        m0_bagset(o, "bufferDataSize", a.size); m0_bagset(o, "bufferAlignment", a.align ? a.align : 4);
        m0_bagset(o, "bufferDataType", dt);
        id st = m0_alloc(C_struct), mem = m0_arr_new();
        for (auto &m : a.members) {
            id o2 = m0_alloc(C_member);
            uint64_t et = data_type(m.type_name);
            m0_bagset(o2, "name", (uint64_t)(uintptr_t)m0_str(m.name.c_str()));
            m0_bagset(o2, "offset", m.offset); m0_bagset(o2, "argumentIndex", (uint64_t)a.index);
            m0_bagset(o2, "dataType", m.count ? 2 : et);
            if (m.count) {
                id at = m0_alloc(C_arrtype);
                m0_bagset(at, "arrayLength", m.count); m0_bagset(at, "elementType", et); m0_bagset(at, "stride", m.size);
                m0_bagset(o2, "arrayType", (uint64_t)(uintptr_t)at);
            }
            if (et == 1) ONCE("nested struct member %s not reflected\n", m.name.c_str());
            m0_arr_add(mem, o2);
        }
        m0_bagset(st, "members", (uint64_t)(uintptr_t)mem);
        m0_bagset(o, "bufferStructType", dt == 1 ? (uint64_t)(uintptr_t)st : 0);
        id pt = m0_alloc(C_ptrtype); m0_bagset(pt, "elementIsArgumentBuffer", 0); m0_bagset(pt, "elementType", dt);
        m0_bagset(pt, "access", (uint64_t)a.access); m0_bagset(pt, "alignment", a.align); m0_bagset(pt, "dataSize", a.size);
        m0_bagset(pt, "elementStructType", dt == 1 ? (uint64_t)(uintptr_t)st : 0);
        m0_bagset(o, "bufferPointerType", (uint64_t)(uintptr_t)pt);
    } else if (a.kind == 1) {
        m0_bagset(o, "textureType", tex_type_of(a.type_name));
        m0_bagset(o, "textureDataType", 3);
    }
    return o;
}
static id func_vattrs(Func *f) {
    if (f->vattrs) return f->vattrs;
    id arr = m0_arr_new();
    for (auto &a : f->attrs) {
        id o = m0_alloc(C_vattr);
        m0_bagset(o, "name", (uint64_t)(uintptr_t)m0_str(a.name.c_str()));
        m0_bagset(o, "attributeIndex", (uint64_t)a.location);
        m0_bagset(o, "attributeType", data_type(a.type_name));
        m0_bagset(o, "isActive", 1); m0_bagset(o, "active", 1);
        m0_arr_add(arr, o);
    }
    return f->vattrs = arr;
}

// ===================================================================== render passes / pipelines
struct RPKey {
    uint32_t ncolor; VkFormat color[8]; VkFormat ds; uint32_t samples;
    uint8_t cload[8], cstore[8], dload, dstore, sload, sstore;
    bool operator<(const RPKey &o) const { return memcmp(this, &o, sizeof *this) < 0; }
};
static std::mutex g_rplock;
static std::map<RPKey, VkRenderPass> g_rps;
static VkRenderPass get_rp(const RPKey &k) {
    std::lock_guard<std::mutex> l(g_rplock);
    auto it = g_rps.find(k);
    if (it != g_rps.end()) return it->second;
    VkAttachmentDescription at[9] = {}; VkAttachmentReference cr[8], dr;
    uint32_t na = 0;
    auto lop = [](uint8_t m) { return m == 1 ? VK_ATTACHMENT_LOAD_OP_LOAD : m == 2 ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_DONT_CARE; };
    auto sop = [](uint8_t m) { return m == 1 || m == 3 ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE; };
    for (uint32_t i = 0; i < k.ncolor; i++) {
        if (k.color[i] == VK_FORMAT_UNDEFINED) { cr[i] = { VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_UNDEFINED }; continue; }
        VkAttachmentDescription &a = at[na];
        a.format = k.color[i]; a.samples = (VkSampleCountFlagBits)k.samples;
        a.loadOp = lop(k.cload[i]); a.storeOp = sop(k.cstore[i]);
        a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.initialLayout = k.cload[i] == 1 ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
        a.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        cr[i] = { na++, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    }
    VkSubpassDescription sp = {}; sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS; sp.colorAttachmentCount = k.ncolor; sp.pColorAttachments = cr;
    if (k.ds != VK_FORMAT_UNDEFINED) {
        VkAttachmentDescription &a = at[na];
        a.format = k.ds; a.samples = (VkSampleCountFlagBits)k.samples;
        a.loadOp = lop(k.dload); a.storeOp = sop(k.dstore); a.stencilLoadOp = lop(k.sload); a.stencilStoreOp = sop(k.sstore);
        // depth images stay in GENERAL: they are sampled too (Blit2DDepth...), and sampling must not need a transition
        a.initialLayout = (k.dload == 1 || k.sload == 1) ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED;
        a.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
        dr = { na++, VK_IMAGE_LAYOUT_GENERAL };
        sp.pDepthStencilAttachment = &dr;
    }
    VkSubpassDependency dep[2] = {};
    dep[0].srcSubpass = VK_SUBPASS_EXTERNAL; dep[0].dstSubpass = 0;
    dep[1].srcSubpass = 0; dep[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    for (auto &d : dep) {
        d.srcStageMask = d.dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        d.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; d.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    }
    VkRenderPassCreateInfo ri = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    ri.attachmentCount = na; ri.pAttachments = at; ri.subpassCount = 1; ri.pSubpasses = &sp; ri.dependencyCount = 2; ri.pDependencies = dep;
    VkRenderPass rp; VK(vkCreateRenderPass(g_dev, &ri, nullptr, &rp));
    g_rps[k] = rp;
    return rp;
}
static RPKey compat_key(RPKey k) {   // load/store ops do not affect compatibility: normalise them for pipeline creation
    memset(k.cload, 0, sizeof k.cload); memset(k.cstore, 0, sizeof k.cstore); k.dload = k.dstore = k.sload = k.sstore = 0;
    return k;
}

struct VAttr { uint32_t loc, binding; VkFormat fmt; uint32_t off; };
struct VBind { uint32_t binding, stride; VkVertexInputRate rate; uint32_t steprate; };
struct Blend { bool en; VkBlendFactor sc, dc, sa, da; VkBlendOp co, ao; uint32_t mask; uint64_t pf; };
struct Pipe {
    Func *vs, *fs; std::vector<VAttr> attrs; std::vector<VBind> binds; Blend blend[8]; uint64_t dpf, spf, samples, topoclass;
    VkDescriptorSetLayout dsl[2]; VkPipelineLayout layout; bool built;
    std::vector<air2spv::Binding> sb[2];
    std::map<std::pair<RPKey, uint32_t>, VkPipeline> variants;
    std::mutex lk;
};
static VkFormat vfmt(uint64_t f) {
    static const VkFormat t[] = {
        VK_FORMAT_UNDEFINED, VK_FORMAT_R8G8_UINT, VK_FORMAT_R8G8B8_UINT, VK_FORMAT_R8G8B8A8_UINT, VK_FORMAT_R8G8_SINT, VK_FORMAT_R8G8B8_SINT, VK_FORMAT_R8G8B8A8_SINT,
        VK_FORMAT_R8G8_UNORM, VK_FORMAT_R8G8B8_UNORM, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8_SNORM, VK_FORMAT_R8G8B8_SNORM, VK_FORMAT_R8G8B8A8_SNORM,
        VK_FORMAT_R16G16_UINT, VK_FORMAT_R16G16B16_UINT, VK_FORMAT_R16G16B16A16_UINT, VK_FORMAT_R16G16_SINT, VK_FORMAT_R16G16B16_SINT, VK_FORMAT_R16G16B16A16_SINT,
        VK_FORMAT_R16G16_UNORM, VK_FORMAT_R16G16B16_UNORM, VK_FORMAT_R16G16B16A16_UNORM, VK_FORMAT_R16G16_SNORM, VK_FORMAT_R16G16B16_SNORM, VK_FORMAT_R16G16B16A16_SNORM,
        VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R16G16B16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32B32_SFLOAT,
        VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R32_SINT, VK_FORMAT_R32G32_SINT, VK_FORMAT_R32G32B32_SINT, VK_FORMAT_R32G32B32A32_SINT, VK_FORMAT_R32_UINT,
        VK_FORMAT_R32G32_UINT, VK_FORMAT_R32G32B32_UINT, VK_FORMAT_R32G32B32A32_UINT, VK_FORMAT_A2B10G10R10_SNORM_PACK32, VK_FORMAT_A2B10G10R10_UNORM_PACK32,
        VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_R8_UINT, VK_FORMAT_R8_SINT, VK_FORMAT_R8_UNORM, VK_FORMAT_R8_SNORM,
        VK_FORMAT_R16_UINT, VK_FORMAT_R16_SINT, VK_FORMAT_R16_UNORM, VK_FORMAT_R16_SNORM, VK_FORMAT_R16_SFLOAT };
    return f < sizeof t / sizeof *t ? t[f] : VK_FORMAT_UNDEFINED;
}
static id arr_at(id arr, unsigned i);   // nil if never created
static id sub(id o, const char *key);   // lazily created sub-object property (nil-safe read: may create)

static void pipe_layout(Pipe *p) {
    // one push-descriptor set for both stages (Vulkan allows a single push set per layout): vertex bindings 0..63, fragment 64..127
    std::vector<VkDescriptorSetLayoutBinding> b;
    for (int s = 0; s < 2; s++) {
        Func *f = s ? p->fs : p->vs;
        if (f) for (auto &x : f->binds) {
            VkDescriptorSetLayoutBinding e = {};
            e.binding = (uint32_t)x.binding; e.descriptorCount = 1;
            e.descriptorType = x.kind == 0 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : x.kind == 1 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLER;
            e.stageFlags = s ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
            b.push_back(e); p->sb[s].push_back(x);
        }
    }
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR; li.bindingCount = (uint32_t)b.size(); li.pBindings = b.data();
    VK(vkCreateDescriptorSetLayout(g_dev, &li, nullptr, &p->dsl[0]));
    VkPipelineLayoutCreateInfo pi = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO }; pi.setLayoutCount = 1; pi.pSetLayouts = p->dsl;
    VK(vkCreatePipelineLayout(g_dev, &pi, nullptr, &p->layout));
    p->built = true;
}

static VkPipeline pipe_variant(Pipe *p, const RPKey &rk, uint32_t topoclass, uint32_t fill) {
    std::lock_guard<std::mutex> l(p->lk);
    if (!p->built) pipe_layout(p);
    RPKey ck = compat_key(rk);
    auto key = std::make_pair(ck, topoclass | (fill << 4));
    auto it = p->variants.find(key);
    if (it != p->variants.end()) return it->second;
    VkPipelineShaderStageCreateInfo st[2] = {};
    uint32_t ns = 0;
    if (p->vs) { st[ns] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO }; st[ns].stage = VK_SHADER_STAGE_VERTEX_BIT; st[ns].module = p->vs->mod; st[ns].pName = "main"; ns++; }
    if (p->fs) { st[ns] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO }; st[ns].stage = VK_SHADER_STAGE_FRAGMENT_BIT; st[ns].module = p->fs->mod; st[ns].pName = "main"; ns++; }
    std::vector<VkVertexInputBindingDescription> vb; std::vector<VkVertexInputAttributeDescription> va;
    std::vector<VkVertexInputBindingDivisorDescriptionEXT> div;
    for (auto &b : p->binds) vb.push_back({ b.binding, b.stride, b.rate });
    for (auto &a : p->attrs) {
        bool used = false;
        if (p->vs) for (auto &x : p->vs->attrs) used |= (uint32_t)x.location == a.loc;
        if (used) va.push_back({ a.loc, a.binding, a.fmt, a.off });
    }
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    vi.vertexBindingDescriptionCount = (uint32_t)vb.size(); vi.pVertexBindingDescriptions = vb.data();
    vi.vertexAttributeDescriptionCount = (uint32_t)va.size(); vi.pVertexAttributeDescriptions = va.data();
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    ia.topology = topoclass == 0 ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST : topoclass == 1 ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO }; vp.viewportCount = 1; vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = fill ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL; rs.lineWidth = 1; rs.depthBiasEnable = VK_TRUE;
    rs.rasterizerDiscardEnable = p->fs ? VK_FALSE : VK_TRUE;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    ms.rasterizationSamples = (VkSampleCountFlagBits)rk.samples;
    VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    ds.minDepthBounds = 0; ds.maxDepthBounds = 1;
    VkPipelineColorBlendAttachmentState cb[8] = {};
    for (uint32_t i = 0; i < rk.ncolor; i++) {
        const Blend &b = p->blend[i];
        cb[i].blendEnable = b.en; cb[i].srcColorBlendFactor = b.sc; cb[i].dstColorBlendFactor = b.dc; cb[i].colorBlendOp = b.co;
        cb[i].srcAlphaBlendFactor = b.sa; cb[i].dstAlphaBlendFactor = b.da; cb[i].alphaBlendOp = b.ao;
        cb[i].colorWriteMask = b.pf ? b.mask : 0;
    }
    VkPipelineColorBlendStateCreateInfo bs = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO }; bs.attachmentCount = rk.ncolor; bs.pAttachments = cb;
    VkDynamicState dyn[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS, VK_DYNAMIC_STATE_BLEND_CONSTANTS,
                             VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE,
                             VK_DYNAMIC_STATE_CULL_MODE_EXT, VK_DYNAMIC_STATE_FRONT_FACE_EXT, VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY_EXT,
                             VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE_EXT, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE_EXT, VK_DYNAMIC_STATE_DEPTH_COMPARE_OP_EXT,
                             VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE_EXT, VK_DYNAMIC_STATE_STENCIL_OP_EXT };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO }; dy.dynamicStateCount = sizeof dyn / sizeof *dyn; dy.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo gi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    gi.stageCount = ns; gi.pStages = st; gi.pVertexInputState = &vi; gi.pInputAssemblyState = &ia; gi.pViewportState = &vp; gi.pRasterizationState = &rs;
    gi.pMultisampleState = &ms; gi.pDepthStencilState = &ds; gi.pColorBlendState = &bs; gi.pDynamicState = &dy; gi.layout = p->layout;
    gi.renderPass = get_rp(ck); gi.subpass = 0;
    VkPipeline pl = VK_NULL_HANDLE;
    VkResult r = vkCreateGraphicsPipelines(g_dev, VK_NULL_HANDLE, 1, &gi, nullptr, &pl);
    if (r != VK_SUCCESS) LOG("vkCreateGraphicsPipelines failed %d (vs %s fs %s)\n", r, p->vs ? p->vs->name.c_str() : "-", p->fs ? p->fs->name.c_str() : "-");
    p->variants[key] = pl;
    return pl;
}

static id new_render_pipeline(id desc, id *reflection) {
    Pipe *p = new Pipe();
    p->vs = X<Func>((id)P(desc, "vertexFunction"));
    p->fs = X<Func>((id)P(desc, "fragmentFunction"));
    id vd = (id)P(desc, "vertexDescriptor");
    if (vd) {
        id la = (id)P(vd, "layouts"), at = (id)P(vd, "attributes");
        for (unsigned i = 0; i < 31; i++) {
            id L = la ? arr_at(la, i) : nullptr;
            if (!L) continue;
            uint64_t stride = P(L, "stride"), fn = P(L, "stepFunction", 1), rate = P(L, "stepRate", 1);
            if (!stride) continue;
            p->binds.push_back({ i, (uint32_t)stride, fn == 2 ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX, (uint32_t)rate });
            if (fn == 0 || (fn == 2 && rate != 1)) ONCE("vertex step function %llu rate %llu not supported\n", (unsigned long long)fn, (unsigned long long)rate);
        }
        for (unsigned i = 0; i < 31; i++) {
            id A = at ? arr_at(at, i) : nullptr;
            if (!A || !P(A, "format")) continue;
            VkFormat f = vfmt(P(A, "format"));
            if (f == VK_FORMAT_UNDEFINED) LOG("vertex format %llu unsupported\n", (unsigned long long)P(A, "format"));
            p->attrs.push_back({ i, (uint32_t)P(A, "bufferIndex"), f, (uint32_t)P(A, "offset") });
        }
    }
    id ca = (id)P(desc, "colorAttachments");
    static const VkBlendFactor bf[] = { VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_SRC_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR,
        VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR, VK_BLEND_FACTOR_DST_ALPHA,
        VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA, VK_BLEND_FACTOR_SRC_ALPHA_SATURATE, VK_BLEND_FACTOR_CONSTANT_COLOR, VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR,
        VK_BLEND_FACTOR_CONSTANT_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA, VK_BLEND_FACTOR_SRC1_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR,
        VK_BLEND_FACTOR_SRC1_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA };
    auto BF = [&](uint64_t v) { return v < 19 ? bf[v] : VK_BLEND_FACTOR_ONE; };
    for (unsigned i = 0; i < 8; i++) {
        id c = ca ? arr_at(ca, i) : nullptr;
        Blend &b = p->blend[i];
        b.pf = P(c, "pixelFormat"); b.en = P(c, "blendingEnabled") != 0;
        b.sc = BF(P(c, "sourceRGBBlendFactor", 1)); b.dc = BF(P(c, "destinationRGBBlendFactor", 0));
        b.sa = BF(P(c, "sourceAlphaBlendFactor", 1)); b.da = BF(P(c, "destinationAlphaBlendFactor", 0));
        b.co = (VkBlendOp)P(c, "rgbBlendOperation", 0); b.ao = (VkBlendOp)P(c, "alphaBlendOperation", 0);
        uint64_t wm = P(c, "writeMask", 0xf);   // Metal: R=8 G=4 B=2 A=1
        b.mask = ((wm & 8) ? VK_COLOR_COMPONENT_R_BIT : 0) | ((wm & 4) ? VK_COLOR_COMPONENT_G_BIT : 0) | ((wm & 2) ? VK_COLOR_COMPONENT_B_BIT : 0) | ((wm & 1) ? VK_COLOR_COMPONENT_A_BIT : 0);
    }
    p->dpf = P(desc, "depthAttachmentPixelFormat"); p->spf = P(desc, "stencilAttachmentPixelFormat");
    p->samples = P(desc, "sampleCount", P(desc, "rasterSampleCount", 1)); p->topoclass = P(desc, "inputPrimitiveTopology");
    if (reflection) {
        id r = m0_alloc(C_refl);
        id va = m0_arr_new(), fa = m0_arr_new();
        if (p->vs) for (auto &a : p->vs->args) m0_arr_add(va, mkarg(a));
        if (p->fs) for (auto &a : p->fs->args) m0_arr_add(fa, mkarg(a));
        m0_bagset(r, "vertexArguments", (uint64_t)(uintptr_t)va); m0_bagset(r, "fragmentArguments", (uint64_t)(uintptr_t)fa);
        *reflection = r;
    }
    return mk(C_pipeline, p);
}

// ===================================================================== command buffers
struct Drawable;
struct Slot {
    VkCommandPool pool; VkCommandBuffer cb; VkFence fence; VkCommandBuffer initcb;
    Buf scratch; VkDeviceSize sused;               // per-command-buffer upload ring (unaligned constant offsets)
    std::vector<void *> handlers; std::vector<Drawable *> presents;
    double t0, t1; id self; id renc, benc, cenc;
    bool committed, done;
    VkSemaphore acq, rel; int swap_img;          // window present: acquire / render-done semaphores, acquired image (-1 none)
    std::mutex lk; std::condition_variable cv;
    std::vector<std::pair<VkBuffer, uint8_t *>> dumps; std::vector<Mem> dumpmem; std::vector<int> dumpframe;
};
struct Queue { int dummy; };
static std::mutex g_slotlock;
static std::vector<Slot *> g_free;
static std::deque<Slot *> g_inflight;
static std::condition_variable g_inflight_cv;
static std::mutex g_inflight_lk;

static Slot *slot_get(void) {
    {
        std::lock_guard<std::mutex> l(g_slotlock);
        if (!g_free.empty()) { Slot *s = g_free.back(); g_free.pop_back(); return s; }
    }
    Slot *s = new Slot();
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO }; pi.queueFamilyIndex = g_qfam; pi.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    VK(vkCreateCommandPool(g_dev, &pi, nullptr, &s->pool));
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO }; ai.commandPool = s->pool; ai.commandBufferCount = 1;
    VK(vkAllocateCommandBuffers(g_dev, &ai, &s->cb));
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO }; VK(vkCreateFence(g_dev, &fi, nullptr, &s->fence));
    s->scratch.len = 4u << 20;
    s->scratch.b = mkbuf(s->scratch.len, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT, g_mt_host, &s->scratch.m);
    s->self = mk(C_cmdbuf, s);
    s->renc = mk(C_renc, nullptr); s->benc = mk(C_benc, s); s->cenc = mk(C_cenc, s);
    static int nslots; LOG("command buffer slot %d created\n", ++nslots);
    return s;
}

// Render encoder state
struct REnc {
    Slot *s; VkCommandBuffer cb; RPKey rk; uint32_t w, h;
    Pipe *pipe; VkPipeline bound; uint32_t boundtopo; DSS *dss; bool dss_dirty;
    VkCullModeFlags cull; VkFrontFace front; uint32_t fill; bool raster_dirty;
    VkBuffer vb[31]; VkDeviceSize vbo[31];
    struct { Buf *b; VkDeviceSize off; } buf[2][31];
    Tex *tex[2][32]; VkSampler samp[2][16];
    bool desc_dirty[2], vb_dirty, has_depth, has_stencil;
};
static REnc *renc(id o) { return X<REnc>(o); }

struct Slot;
struct Drawable { id self; Tex *tex; id texo; id layer; bool busy; int idx; Slot *slot; };
struct Layer { Drawable *d[3]; uint64_t w, h, pf; std::mutex lk; std::condition_variable cv; int next; };

static int g_frames;
static double g_fps_t0;
static void write_dump(uint8_t *p, uint32_t w, uint32_t h, uint64_t pf, int frame) {
    char fn[256]; const char *dir = getenv("H2_DUMP_DIR"); snprintf(fn, sizeof fn, "%s/frame%05d.ppm", dir ? dir : "/data/local/tmp/h2m0/frames", frame);
    FILE *f = fopen(fn, "wb");
    if (!f) { LOG("cannot write %s\n", fn); return; }
    fprintf(f, "P6\n%u %u\n255\n", w, h);
    std::vector<uint8_t> row(w * 3);
    bool bgra = pf == 80 || pf == 81;
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            uint8_t *s = p + ((size_t)y * w + x) * 4;
            row[x * 3 + 0] = bgra ? s[2] : s[0]; row[x * 3 + 1] = s[1]; row[x * 3 + 2] = bgra ? s[0] : s[2];
        }
        fwrite(row.data(), 1, row.size(), f);
    }
    fclose(f);
    LOG("frame %d written to %s\n", frame, fn);
}

// released buffers: destroyed once every command buffer that could still use them has completed
struct PendingFree { VkBuffer b; VkDeviceMemory m; uint64_t serial; };
static std::mutex g_pf_lk; static std::deque<PendingFree> g_pf;
static std::atomic<uint64_t> g_submitted, g_completed;
static uint64_t g_freed_bytes, g_freed_n;
static void buf_dealloc(id o) {
    Buf *b = X<Buf>(o);
    if (!b) return;
    std::lock_guard<std::mutex> l(g_pf_lk);
    g_pf.push_back({ b->b, b->m.own ? b->m.m : VK_NULL_HANDLE, g_submitted.load() });
    if (b->m.own) { g_freed_bytes += b->len; g_freed_n++; }
    if ((g_freed_n & 255) == 1 && b->m.own) LOG("released buffers freed: %llu, %llu MB\n", (unsigned long long)g_freed_n, (unsigned long long)(g_freed_bytes >> 20));
    HDR(o)->ext = nullptr;
    delete b;
}
static void pf_drain(void) {
    std::lock_guard<std::mutex> l(g_pf_lk);
    uint64_t done = g_completed.load();
    while (!g_pf.empty() && g_pf.front().serial + 2 <= done) {
        vkDestroyBuffer(g_dev, g_pf.front().b, nullptr);
        if (g_pf.front().m) vkFreeMemory(g_dev, g_pf.front().m, nullptr);
        g_pf.pop_front();
    }
}
static void complete_thread(void) {
    for (;;) {
        Slot *s;
        {
            std::unique_lock<std::mutex> l(g_inflight_lk);
            g_inflight_cv.wait(l, [] { return !g_inflight.empty(); });
            s = g_inflight.front();
        }
        VkResult r = vkWaitForFences(g_dev, 1, &s->fence, VK_TRUE, 10ull * 1000000000ull);
        if (r == VK_TIMEOUT) { LOG("GPU timeout (10 s) on a command buffer, still waiting\n"); continue; }
        if (r != VK_SUCCESS) { LOG("vkWaitForFences: %d (device lost?)\n", r); abort(); }
        { std::lock_guard<std::mutex> l(g_inflight_lk); g_inflight.pop_front(); }
        s->t1 = now_s();
        for (size_t i = 0; i < s->dumps.size(); i++) {
            Drawable *d = s->presents.empty() ? nullptr : s->presents[0];
            if (d) write_dump(s->dumps[i].second, (uint32_t)d->tex->w, (uint32_t)d->tex->h, d->tex->pf, s->dumpframe[i]);
            vkDestroyBuffer(g_dev, s->dumps[i].first, nullptr);
            vkFreeMemory(g_dev, s->dumpmem[i].m, nullptr);
        }
        s->dumps.clear(); s->dumpmem.clear(); s->dumpframe.clear();
        for (void *h : s->handlers) {
            struct blk { void *isa; int flags, res; void (*invoke)(void *, id); } *b = (struct blk *)h;
            b->invoke(b, s->self);
            m0_block_release(h);
        }
        s->handlers.clear();
        for (Drawable *d : s->presents) {
            Layer *L = X<Layer>(d->layer);
            std::lock_guard<std::mutex> l(L->lk); d->busy = false; L->cv.notify_all();
        }
        s->presents.clear();
        if (s->initcb) { std::lock_guard<std::mutex> l(g_initlock); vkFreeCommandBuffers(g_dev, g_initpool, 1, &s->initcb); s->initcb = VK_NULL_HANDLE; }
        { std::lock_guard<std::mutex> l(s->lk); s->done = true; s->cv.notify_all(); }
        g_completed++; pf_drain();
        // the game may still read GPUEndTime / wait on this buffer; recycle only once it asks for a new one (slot reuse is
        // safe: the object identity stays, state is reset at begin)
        std::lock_guard<std::mutex> l(g_slotlock);
        g_free.insert(g_free.begin(), s);
    }
}

static id cmdbuf_new(void) {
    Slot *s = slot_get();
    VK(vkResetCommandPool(g_dev, s->pool, 0));
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO }; bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK(vkBeginCommandBuffer(s->cb, &bi));
    VK(vkResetFences(g_dev, 1, &s->fence));
    s->sused = 0; s->committed = s->done = false; s->t0 = s->t1 = 0;
    return s->self;
}

// scratch copy for constant buffers bound at offsets the device cannot use directly (minStorageBufferOffsetAlignment 64)
static void bind_info(Slot *s, Buf *b, VkDeviceSize off, VkDescriptorBufferInfo *bi) {
    if (!b) { Buf *d = X<Buf>(g_dummy_buf); *bi = { d->b, 0, VK_WHOLE_SIZE }; return; }
    VkDeviceSize full = ((b->len + 15) & ~15ull);
    if ((off & 63) == 0) { VkDeviceSize n = full > off ? full - off : 16; if (n > (128u << 20)) n = 128u << 20; *bi = { b->b, off, n }; return; }
    if (!b->m.map) { ONCE("unaligned constant offset in GPU-only memory: bound aligned down (wrong data)\n"); *bi = { b->b, off & ~63ull, VK_WHOLE_SIZE }; return; }
    VkDeviceSize n = b->len - off; if (n > 65536) n = 65536;
    if (s->sused + n + 64 > s->scratch.len) { ONCE("scratch ring full: binding unaligned offset directly (wrong data)\n"); *bi = { b->b, off & ~63ull, VK_WHOLE_SIZE }; return; }
    VkDeviceSize o = (s->sused + 63) & ~63ull;
    memcpy(s->scratch.m.map + o, b->m.map + off, n);
    s->sused = o + n;
    *bi = { s->scratch.b, o, n };
    static long cnt; if ((++cnt & 0xffff) == 1) LOG("unaligned constant offsets copied: %ld\n", cnt);
}

static void renc_flush(REnc *e, uint32_t topo) {
    Pipe *p = e->pipe;
    if (!p) return;
    uint32_t tc = topo <= 0 ? 0 : topo <= 2 ? 1 : 2;
    VkPipeline pl = pipe_variant(p, e->rk, tc, e->fill);
    if (pl != e->bound) { vkCmdBindPipeline(e->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl); e->bound = pl; e->desc_dirty[0] = e->desc_dirty[1] = e->vb_dirty = true; }
    if (topo != e->boundtopo) { p_topo(e->cb, (VkPrimitiveTopology)topo); e->boundtopo = topo; }
    if (e->raster_dirty) { p_cull(e->cb, e->cull); p_front(e->cb, e->front); e->raster_dirty = false; }
    if (e->dss_dirty) {
        DSS *d = e->dss;
        DSS def = { VK_COMPARE_OP_ALWAYS, false, {}, {} };
        if (!d) { def.front = def.back = stencil_face(nullptr); d = &def; }
        p_dte(e->cb, e->has_depth); p_dwe(e->cb, e->has_depth && d->dwrite); p_dcmp(e->cb, d->dcmp);
        bool st = e->has_stencil && (d->front.active || d->back.active);
        p_ste(e->cb, st);
        p_sop(e->cb, VK_STENCIL_FACE_FRONT_BIT, d->front.fail, d->front.pass, d->front.dfail, d->front.cmp);
        p_sop(e->cb, VK_STENCIL_FACE_BACK_BIT, d->back.fail, d->back.pass, d->back.dfail, d->back.cmp);
        vkCmdSetStencilCompareMask(e->cb, VK_STENCIL_FACE_FRONT_BIT, d->front.rmask); vkCmdSetStencilCompareMask(e->cb, VK_STENCIL_FACE_BACK_BIT, d->back.rmask);
        vkCmdSetStencilWriteMask(e->cb, VK_STENCIL_FACE_FRONT_BIT, d->front.wmask); vkCmdSetStencilWriteMask(e->cb, VK_STENCIL_FACE_BACK_BIT, d->back.wmask);
        e->dss_dirty = false;
    }
    if (e->vb_dirty) {
        for (auto &b : p->binds) {
            Buf *vb = e->buf[0][b.binding].b;
            if (!vb) vb = X<Buf>(g_dummy_buf);
            VkDeviceSize o = e->buf[0][b.binding].off;
            vkCmdBindVertexBuffers(e->cb, b.binding, 1, &vb->b, &o);
        }
        e->vb_dirty = false;
    }
    if (e->desc_dirty[0] || e->desc_dirty[1]) {
        VkWriteDescriptorSet w[128]; VkDescriptorBufferInfo bi[128]; VkDescriptorImageInfo ii[128];
        uint32_t n = 0;
        for (int s = 0; s < 2; s++)
        for (auto &x : p->sb[s]) {
            if (n >= 128) break;
            w[n] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            w[n].dstBinding = (uint32_t)x.binding; w[n].descriptorCount = 1;
            if (x.kind == 0) {
                w[n].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                bind_info(e->s, e->buf[s][x.index].b, e->buf[s][x.index].off, &bi[n]);
                w[n].pBufferInfo = &bi[n];
            } else if (x.kind == 1) {
                Tex *t = e->tex[s][x.index];
                if (!t) t = X<Tex>(g_dummy_tex[0]);
                w[n].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
                ii[n] = { VK_NULL_HANDLE, t->view, t->rest };
                w[n].pImageInfo = &ii[n];
            } else {
                VkSampler sm = e->samp[s][x.index];
                w[n].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
                ii[n] = { sm ? sm : g_dummy_samp, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };
                w[n].pImageInfo = &ii[n];
            }
            n++;
        }
        if (n) p_push(e->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p->layout, 0, n, w);
        e->desc_dirty[0] = e->desc_dirty[1] = false;
    }
}

static void set_viewport(REnc *e, double x, double y, double w, double h, double zn, double zf) {
    VkViewport v = { (float)x, (float)(y + h), (float)w, (float)-h, (float)zn, (float)zf };   // Metal is Y-up in NDC
    vkCmdSetViewport(e->cb, 0, 1, &v);
}

static id begin_render(Slot *s, id rpd) {
    REnc *e = X<REnc>(s->renc);
    if (!e) { e = new REnc(); HDR(s->renc)->ext = e; }
    memset((void *)e, 0, sizeof *e);
    e->s = s; e->cb = s->cb;
    RPKey &k = e->rk;
    memset(&k, 0, sizeof k);
    k.samples = 1;
    VkImageView views[9]; uint32_t nv = 0; VkClearValue cv[9] = {};
    uint32_t w = 0, h = 0;
    id ca = (id)P(rpd, "colorAttachments");
    for (unsigned i = 0; i < 8; i++) {
        id a = ca ? arr_at(ca, i) : nullptr;
        Tex *t = a ? X<Tex>((id)P(a, "texture")) : nullptr;
        if (!t) continue;
        k.ncolor = i + 1;
        k.color[i] = t->f.vk; k.samples = (uint32_t)t->samples;
        k.cload[i] = (uint8_t)P(a, "loadAction", 0); k.cstore[i] = (uint8_t)P(a, "storeAction", 1);
        if (P(a, "resolveTexture")) ONCE("MSAA resolve not implemented\n");
        uint64_t lvl = P(a, "level"), sl = P(a, "slice") + P(a, "depthPlane");
        views[nv] = attach_view(t, lvl, sl);
        uint32_t tw = (uint32_t)((t->w >> lvl) ? (t->w >> lvl) : 1), th = (uint32_t)((t->h >> lvl) ? (t->h >> lvl) : 1);
        if (!w || tw < w) w = tw;
        if (!h || th < h) h = th;
        cv[nv].color.float32[0] = (float)PD(a, "clearR", 0); cv[nv].color.float32[1] = (float)PD(a, "clearG", 0);
        cv[nv].color.float32[2] = (float)PD(a, "clearB", 0); cv[nv].color.float32[3] = (float)PD(a, "clearA", 1);
        nv++;
    }
    id da = (id)P(rpd, "depthAttachment"), sa = (id)P(rpd, "stencilAttachment");
    Tex *dt = da ? X<Tex>((id)P(da, "texture")) : nullptr, *st = sa ? X<Tex>((id)P(sa, "texture")) : nullptr;
    Tex *dst = dt ? dt : st;
    if (dt && st && dt->root != st->root) ONCE("separate depth and stencil textures not supported\n");
    if (dst) {
        k.ds = dst->f.vk; k.samples = (uint32_t)dst->samples;
        e->has_depth = dst->f.depth; e->has_stencil = dst->f.stencil;
        k.dload = dt ? (uint8_t)P(da, "loadAction", 0) : 0; k.dstore = dt ? (uint8_t)P(da, "storeAction", 0) : 0;
        k.sload = st ? (uint8_t)P(sa, "loadAction", 0) : 0; k.sstore = st ? (uint8_t)P(sa, "storeAction", 0) : 0;
        if (!st && dst->f.stencil) { k.sload = k.dload; k.sstore = k.dstore; }
        views[nv] = attach_view(dst, dt ? P(da, "level") : 0, dt ? P(da, "slice") : 0);
        cv[nv].depthStencil.depth = (float)(da ? PD(da, "clearDepth", 1.0) : 1.0);
        cv[nv].depthStencil.stencil = (uint32_t)(sa ? P(sa, "clearStencil") : 0);
        if (!w || dst->w < w) w = (uint32_t)dst->w;
        if (!h || dst->h < h) h = (uint32_t)dst->h;
        nv++;
    }
    if (!w) { w = (uint32_t)P(rpd, "renderTargetWidth", 1); h = (uint32_t)P(rpd, "renderTargetHeight", 1); }
    e->w = w; e->h = h;
    VkRenderPass rp = get_rp(k);
    VkFramebufferCreateInfo fi = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
    fi.renderPass = rp; fi.attachmentCount = nv; fi.pAttachments = views; fi.width = w; fi.height = h; fi.layers = 1;
    // framebuffers are cached by their attachments (views live as long as their textures)
    static std::mutex fblk; static std::map<std::vector<uint64_t>, VkFramebuffer> fbs;
    std::vector<uint64_t> fk; fk.push_back((uint64_t)rp); fk.push_back(((uint64_t)w << 32) | h);
    for (uint32_t i = 0; i < nv; i++) fk.push_back((uint64_t)views[i]);
    VkFramebuffer fb;
    {
        std::lock_guard<std::mutex> l(fblk);
        auto it = fbs.find(fk);
        if (it != fbs.end()) fb = it->second;
        else { VK(vkCreateFramebuffer(g_dev, &fi, nullptr, &fb)); fbs[fk] = fb; }
    }
    VkRenderPassBeginInfo bi = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    bi.renderPass = rp; bi.framebuffer = fb; bi.renderArea = { { 0, 0 }, { w, h } }; bi.clearValueCount = nv; bi.pClearValues = cv;
    vkCmdBeginRenderPass(s->cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
    set_viewport(e, 0, 0, w, h, 0, 1);
    VkRect2D sc = { { 0, 0 }, { w, h } }; vkCmdSetScissor(s->cb, 0, 1, &sc);
    vkCmdSetDepthBias(s->cb, 0, 0, 0);
    float bc[4] = { 0, 0, 0, 0 }; vkCmdSetBlendConstants(s->cb, bc);
    vkCmdSetStencilReference(s->cb, VK_STENCIL_FACE_FRONT_AND_BACK, 0);
    e->cull = VK_CULL_MODE_NONE; e->front = VK_FRONT_FACE_CLOCKWISE; e->raster_dirty = true; e->dss_dirty = true;
    e->boundtopo = ~0u; e->desc_dirty[0] = e->desc_dirty[1] = true; e->vb_dirty = true;
    return s->renc;
}

// ===================================================================== ObjC method implementations
#define U (void)_c
typedef struct { double x, y, z, w; } D4;
typedef struct { double w, h; } CGSz;
struct MTLSize { uint64_t w, h, d; };
struct MTLOrigin { uint64_t x, y, z; };
struct SizeAlign { uint64_t size, align; };

// ---- device
static id dev_name(id, SEL _c) { U; return m0_str("Apple M1 (Vulkan: Adreno)"); }
static uint64_t dev_registry(id, SEL _c) { U; return 0x1000; }
static uint64_t dev_wset(id, SEL _c) { U; return 4ull << 30; }
static long dev_no(id, SEL _c) { U; return 0; }
static long dev_yes(id, SEL _c) { U; return 1; }
static long dev_feature(id, SEL _c, uint64_t fs) { U; return fs >= 10000 && fs <= 10005; }
static long dev_family(id, SEL _c, uint64_t f) { U; return f == 1001 || f == 1002 || f == 2001 || f == 2002 || f == 3001 || f == 5001 || f == 5002 || f == 3002; }
static uint64_t dev_maxavail(id, SEL _c, uint64_t al) { U; (void)al; return 1ull << 30; }
static SizeAlign dev_heapbuf(id, SEL _c, uint64_t len, uint64_t opts) {
    U; (void)opts;
    static VkDeviceSize al;
    if (!al) {   // buffer alignment from a real buffer with the usage new_buffer uses
        VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO }; bi.size = 256;
        bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
        VkBuffer b; VK(vkCreateBuffer(g_dev, &bi, nullptr, &b));
        VkMemoryRequirements r; vkGetBufferMemoryRequirements(g_dev, b, &r); vkDestroyBuffer(g_dev, b, nullptr);
        al = r.alignment < 256 ? 256 : r.alignment;
    }
    uint64_t n = (((len ? len : 4) + 15) & ~15ull);
    SizeAlign r = { (n + al - 1) / al * al, al }; return r;
}
static SizeAlign dev_heaptex(id, SEL _c, id d) {
    U;
    uint64_t k[9] = { P(d, "pixelFormat", 70), P(d, "textureType", 2), P(d, "width", 1), P(d, "height", 1), P(d, "depth", 1),
                      P(d, "mipmapLevelCount", 1), P(d, "arrayLength", 1), P(d, "sampleCount", 1), P(d, "usage", 1) };
    static std::mutex lk; static std::map<std::vector<uint64_t>, SizeAlign> cache;
    std::vector<uint64_t> key(k, k + 9);
    { std::lock_guard<std::mutex> l(lk); auto it = cache.find(key); if (it != cache.end()) return it->second; }
    VkMemoryRequirements mr = {}; t_probe = &mr;
    make_tex(k[0], k[1], k[2], k[3], k[4], k[5], k[6], k[7], k[8]);
    t_probe = nullptr;
    SizeAlign r = { mr.size, mr.alignment };
    std::lock_guard<std::mutex> l(lk); cache[key] = r;
    return r;
}
static id dev_newqueue(id, SEL _c) { U; return mk(C_queue, new Queue()); }
static id dev_newqueue1(id, SEL _c, uint64_t n) { U; (void)n; return mk(C_queue, new Queue()); }
static id dev_newbuf(id, SEL _c, uint64_t len, uint64_t opts) { U; return new_buffer(len, opts); }
static id dev_newtex(id, SEL _c, id d) { U; return tex_from_desc(d); }
static id dev_newsamp(id, SEL _c, id d) { U; Samp *s = new Samp(); s->s = mksampler(d); return mk(C_sampler, s); }
static id dev_newdss(id, SEL _c, id d) {
    U; DSS *s = new DSS();
    s->dcmp = (VkCompareOp)P(d, "depthCompareFunction", 7); s->dwrite = P(d, "depthWriteEnabled") != 0;
    s->front = stencil_face((id)P(d, "frontFaceStencil")); s->back = stencil_face((id)P(d, "backFaceStencil"));
    return mk(C_dss, s);
}
static id dev_newlib(id, SEL _c, void *data, id *err) {
    U; if (err) *err = nullptr;
    DData *d = (DData *)data;
    if (!d || d->magic != 0x44444154) { LOG("newLibraryWithData: not a dispatch_data object\n"); return nullptr; }
    Lib *l = load_library((const uint8_t *)d->p, d->n);
    return l ? mk(C_library, l) : nullptr;
}
static id dev_newlibsrc(id, SEL _c, id src, id opts, id *err) {
    U; (void)opts; if (err) *err = nullptr;
    const char *s = m0_cstr(src);
    LOG("newLibraryWithSource (MSL source, %zu chars) not supported\n", s ? strlen(s) : 0);
    return nullptr;
}
static id dev_newrpso(id, SEL _c, id desc, uint64_t opts, id *refl, id *err) { U; (void)opts; if (err) *err = nullptr; return new_render_pipeline(desc, refl); }
static id dev_newcpso(id, SEL _c, id fn, id *err) { U; (void)fn; if (err) *err = nullptr; ONCE("compute pipelines are stubs\n"); return mk(C_cpipe, nullptr); }
static id dev_newcpso2(id, SEL _c, id desc, uint64_t o, id *refl, id *err) {
    U; (void)desc; (void)o; if (err) *err = nullptr; ONCE("compute pipelines are stubs\n");
    if (refl) { id r = m0_alloc(C_refl); m0_bagset(r, "arguments", (uint64_t)(uintptr_t)m0_arr_new()); *refl = r; }
    return mk(C_cpipe, nullptr);
}
static id dev_newheap(id, SEL _c, id d) {
    U;
    Heap *hp = new Heap(); hp->size = P(d, "size"); if (!hp->size) hp->size = 1 << 20;
    uint64_t opts = P(d, "resourceOptions", 0), storage = P(d, "storageMode", (opts >> 4) & 15);
    hp->type = storage == 2 ? g_mt_local : g_mt_read;   // host-visible + cached: the type that also takes optimal images (Adreno: 0x11)
    VkMemoryAllocateInfo a = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO }; a.allocationSize = hp->size; a.memoryTypeIndex = hp->type;
    VK(vkAllocateMemory(g_dev, &a, nullptr, &hp->m));
    if (hp->type != g_mt_local) VK(vkMapMemory(g_dev, hp->m, 0, VK_WHOLE_SIZE, 0, (void **)&hp->map));
    id h = m0_alloc(C_heap); m0_bagset(h, "size", hp->size);   // bag class: its hidden pointer holds the properties
    m0_bagset(h, "m0heap", (uint64_t)(uintptr_t)hp);
    static uint64_t tot; static int n; tot += P(d, "size"); n++;
    LOG("heap %d: %llu MB (heaps total %llu MB)\n", n, (unsigned long long)(P(d, "size") >> 20), (unsigned long long)(tot >> 20));
    return h;
}
static id dev_newdummy(id, SEL _c) { U; return m0_alloc(C_dummy); }
static id dev_newargenc(id, SEL _c, id args) { U; (void)args; LOG("newArgumentEncoderWithArguments: argument buffers not supported\n"); return nullptr; }
static id dev_newicb(id, SEL _c, id d, uint64_t n, uint64_t o) { U; (void)d; (void)n; (void)o; LOG("indirect command buffers not supported\n"); return nullptr; }

// ---- heap (placement ignored: each resource gets its own memory)
static id heap_newbuf(id, SEL _c, uint64_t len, uint64_t opts) { U; return new_buffer(len, opts); }
static id heap_newbuf_off(id self, SEL _c, uint64_t len, uint64_t opts, uint64_t off) {
    U; t_place = (Heap *)(uintptr_t)P(self, "m0heap"); t_place_off = off; id r = new_buffer(len, opts); t_place = nullptr; return r;
}
static id heap_newtex_off(id self, SEL _c, id d, uint64_t off) {
    U; t_place = (Heap *)(uintptr_t)P(self, "m0heap"); t_place_off = off; id r = tex_from_desc(d); t_place = nullptr; return r;
}
static uint64_t heap_maxavail(id self, SEL _c, uint64_t al) { U; (void)al; return P(self, "size", 1ull << 30); }
static uint64_t res_purge(id, SEL _c, uint64_t st) { U; (void)st; return 2; }   // NonVolatile

// ---- buffer
static void *buf_contents(id self, SEL _c) { U; return X<Buf>(self)->m.map; }
static uint64_t buf_length(id self, SEL _c) { U; return X<Buf>(self)->len; }
static uint64_t buf_storage(id self, SEL _c) { U; return (X<Buf>(self)->opts >> 4) & 0xf; }

// ---- texture
#define TP(n, f) static uint64_t tex_##n(id self, SEL _c) { U; Tex *t = X<Tex>(self); return f; }
TP(width, t->w) TP(height, t->h) TP(depth, t->d) TP(pf, t->pf) TP(type, t->type) TP(mips, t->mips) TP(samples, t->samples) TP(usage, t->usage)
TP(layers, (t->type == 5 || t->type == 6) ? t->layers / 6 : t->layers) TP(storage, 2)
static id tex_view(id self, SEL _c, uint64_t pf, uint64_t type, uint64_t m0, uint64_t mn, uint64_t l0, uint64_t ln) {
    U; Tex *s = X<Tex>(self), *t = new Tex();
    t->root = s->root; t->img = s->img; t->f = fmt_of(pf); t->pf = pf; t->type = type; t->mip0 = s->mip0 + (uint32_t)m0; t->layer0 = s->layer0 + (uint32_t)l0;
    t->w = (s->w >> m0) ? s->w >> m0 : 1; t->h = (s->h >> m0) ? s->h >> m0 : 1; t->d = s->d; t->mips = mn; t->layers = ln; t->samples = s->samples; t->usage = s->usage;
    t->aspect = s->aspect; t->rest = s->rest;
    if (t->f.vk == VK_FORMAT_UNDEFINED) t->f = s->f;
    VkImageAspectFlags va = (t->f.depth || t->f.stencil) ? (t->f.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_STENCIL_BIT) : VK_IMAGE_ASPECT_COLOR_BIT;
    t->view = mkview(t, view_type(type), t->f.vk, va, t->mip0, (uint32_t)mn, t->layer0, (uint32_t)ln, t->f.sw);
    return mk(C_texture, t);
}

// ---- sampler / function / library
static id lib_func(id self, SEL _c, id name) {
    U; Lib *l = X<Lib>(self); const char *n = m0_cstr(name);
    auto it = n ? l->funcs.find(n) : l->funcs.end();
    if (it == l->funcs.end()) { LOG("newFunctionWithName %s: not in library\n", n ? n : "nil"); return nullptr; }
    return mk(C_function, it->second);
}
static id fn_name(id self, SEL _c) { U; return m0_str(X<Func>(self)->name.c_str()); }
static id fn_vattrs(id self, SEL _c) { U; return func_vattrs(X<Func>(self)); }
static uint64_t fn_type(id self, SEL _c) { U; return X<Func>(self)->stage ? 2 : 1; }
static long fn_zero(id, SEL _c) { U; return 0; }

// ---- descriptors (bag objects): sub-object getters and float setters
static id sub(id o, const char *key) { return (id)P(o, key); }
struct MArr { Cls *elem; std::vector<id> v; };
static id arr_at(id arr, unsigned i) { MArr *a = X<MArr>(arr); return a && i < a->v.size() ? a->v[i] : nullptr; }
static id marr_get(id self, SEL _c, uint64_t i) {
    U; MArr *a = X<MArr>(self);
    if (i >= a->v.size()) a->v.resize(i + 1);
    if (!a->v[i]) a->v[i] = m0_alloc(a->elem);
    return a->v[i];
}
static void marr_set(id self, SEL _c, id o, uint64_t i) { U; MArr *a = X<MArr>(self); if (i >= a->v.size()) a->v.resize(i + 1); a->v[i] = o; }
static id lazy(id self, const char *key, Cls *c, Cls *elem) {
    id v = (id)P(self, key);
    if (!v) {
        if (elem) { MArr *a = new MArr(); a->elem = elem; v = mk(C_mtlarray, a); }
        else v = m0_alloc(c);
        m0_bagset(self, key, (uint64_t)(uintptr_t)v);
    }
    return v;
}
#define LAZY(fn, key, cls, elem) static id fn(id self, SEL _c) { U; return lazy(self, key, cls ? m0_objc_class(cls) : nullptr, elem ? m0_objc_class(elem) : nullptr); }
LAZY(rpd_colors, "colorAttachments", (const char *)nullptr, "MTLRenderPassColorAttachmentDescriptor")
LAZY(rpd_depth, "depthAttachment", "MTLRenderPassDepthAttachmentDescriptor", (const char *)nullptr)
LAZY(rpd_stencil, "stencilAttachment", "MTLRenderPassStencilAttachmentDescriptor", (const char *)nullptr)
LAZY(pd_colors, "colorAttachments", (const char *)nullptr, "MTLRenderPipelineColorAttachmentDescriptor")
LAZY(pd_vdesc, "vertexDescriptor", "MTLVertexDescriptor", (const char *)nullptr)
LAZY(vd_attrs, "attributes", (const char *)nullptr, "MTLVertexAttributeDescriptor")
LAZY(vd_layouts, "layouts", (const char *)nullptr, "MTLVertexBufferLayoutDescriptor")
LAZY(dsd_front, "frontFaceStencil", "MTLStencilDescriptor", (const char *)nullptr)
LAZY(dsd_back, "backFaceStencil", "MTLStencilDescriptor", (const char *)nullptr)
static id rpd_new(Cls *self, SEL _c) { U; return m0_autorelease(MSG(id, m0_alloc(self), "init")); }   // +renderPassDescriptor is autoreleased
// last release of a render pass descriptor: free it with its attachment descriptors (all made by lazy())
static void rpd_free_sub(id o) {
    if (!o) return;
    if (*(Cls **)o == C_mtlarray) { MArr *a = X<MArr>(o); if (a) { for (id e : a->v) rpd_free_sub(e); delete a; } free(HDR(o)); return; }
    m0_obj_free(o);
}
static void rpd_dealloc(id o) {
    rpd_free_sub((id)P(o, "colorAttachments")); rpd_free_sub((id)P(o, "depthAttachment")); rpd_free_sub((id)P(o, "stencilAttachment"));
    m0_obj_free(o);
}
static void ca_clearcolor(id self, SEL _c, double r, double g, double b, double a) { U; SD(self, "clearR", r); SD(self, "clearG", g); SD(self, "clearB", b); SD(self, "clearA", a); }
static void da_cleardepth(id self, SEL _c, double d) { U; SD(self, "clearDepth", d); }
static void sd_lodmin(id self, SEL _c, float v) { U; SD(self, "lodMinClamp", v); }
static void sd_lodmax(id self, SEL _c, float v) { U; SD(self, "lodMaxClamp", v); }

// ---- queue / command buffer
static id q_cmdbuf(id, SEL _c) { U; return cmdbuf_new(); }
static Slot *SL(id o) { return X<Slot>(o); }
static id cb_renc(id self, SEL _c, id rpd) { U; return begin_render(SL(self), rpd); }
static id cb_benc(id self, SEL _c) { U; return SL(self)->benc; }
static id cb_cenc(id self, SEL _c) { U; return SL(self)->cenc; }
static void cb_present(id self, SEL _c, id drawable) {
    U; Drawable *d = X<Drawable>(drawable);
    if (!d) return;
    { Layer *L = X<Layer>(d->layer); std::lock_guard<std::mutex> l(L->lk); d->busy = true; d->slot = SL(self); }   // in flight until its command buffer completes
    SL(self)->presents.push_back(d);
    static int n; static double t0; double t = now_s();
    if (!t0) t0 = t;
    static double tpurge; if (t - tpurge > 5) { tpurge = t; std::thread([] { mallopt(M_PURGE_ALL, 0); }).detach(); }   // hand freed memory back
    if (++n % 300 == 0) { LOG("%d frames presented, %.1f fps\n", n, 300.0 / (t - t0)); t0 = t; }
}
static void cb_handler(id self, SEL _c, void *blk) { U; SL(self)->handlers.push_back(m0_block_copy(blk)); }
// ---- window present: the drawable is blitted into an Android swapchain image (the host sets m0_window)
extern "C" { ANativeWindow *volatile m0_window; }
static VkSurfaceKHR g_surf; static VkSwapchainKHR g_swap; static ANativeWindow *g_swap_win;
static std::vector<VkImage> g_swap_imgs; static VkExtent2D g_swap_ext; static bool g_swap_bad;
static bool swap_ensure(void) {
    ANativeWindow *w = m0_window;
    if (!w) return false;
    if (g_swap && w == g_swap_win && !g_swap_bad) return true;
    vkDeviceWaitIdle(g_dev);
    if (w != g_swap_win) {
        if (g_swap) { vkDestroySwapchainKHR(g_dev, g_swap, nullptr); g_swap = VK_NULL_HANDLE; }
        if (g_surf) { vkDestroySurfaceKHR(g_inst, g_surf, nullptr); g_surf = VK_NULL_HANDLE; }
        VkAndroidSurfaceCreateInfoKHR si = { VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR }; si.window = w;
        if (vkCreateAndroidSurfaceKHR(g_inst, &si, nullptr, &g_surf) != VK_SUCCESS) { LOG("vkCreateAndroidSurfaceKHR failed\n"); return false; }
        g_swap_win = w;
        VkBool32 ok = 0; vkGetPhysicalDeviceSurfaceSupportKHR(g_pd, g_qfam, g_surf, &ok);
        if (!ok) LOG("queue family cannot present to the window?\n");
    }
    VkSurfaceCapabilitiesKHR c; vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_pd, g_surf, &c);
    uint32_t nf = 0; vkGetPhysicalDeviceSurfaceFormatsKHR(g_pd, g_surf, &nf, nullptr);
    std::vector<VkSurfaceFormatKHR> fm(nf); vkGetPhysicalDeviceSurfaceFormatsKHR(g_pd, g_surf, &nf, fm.data());
    VkSurfaceFormatKHR f = fm[0];
    for (auto &x : fm) if (x.format == VK_FORMAT_R8G8B8A8_UNORM || x.format == VK_FORMAT_B8G8R8A8_UNORM) { f = x; break; }
    VkExtent2D e = c.currentExtent;
    if (e.width == 0xffffffffu) { e.width = (uint32_t)ANativeWindow_getWidth(w); e.height = (uint32_t)ANativeWindow_getHeight(w); }
    VkSwapchainCreateInfoKHR ci = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    ci.surface = g_surf; ci.minImageCount = c.minImageCount < 3 ? 3 : c.minImageCount;
    if (c.maxImageCount && ci.minImageCount > c.maxImageCount) ci.minImageCount = c.maxImageCount;
    ci.imageFormat = f.format; ci.imageColorSpace = f.colorSpace; ci.imageExtent = e; ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;   // the compositor rotates if the panel is not landscape
    if (!(c.supportedTransforms & ci.preTransform)) ci.preTransform = c.currentTransform;
    ci.compositeAlpha = (c.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    ci.presentMode = getenv("H2_NOVSYNC") ? VK_PRESENT_MODE_MAILBOX_KHR : VK_PRESENT_MODE_FIFO_KHR;
    uint32_t npm = 0; vkGetPhysicalDeviceSurfacePresentModesKHR(g_pd, g_surf, &npm, nullptr);
    std::vector<VkPresentModeKHR> pm(npm); vkGetPhysicalDeviceSurfacePresentModesKHR(g_pd, g_surf, &npm, pm.data());
    bool have = false; for (auto m : pm) if (m == ci.presentMode) have = true;
    if (!have) ci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    ci.clipped = VK_TRUE; ci.oldSwapchain = g_swap;
    VkSwapchainKHR ns;
    if (vkCreateSwapchainKHR(g_dev, &ci, nullptr, &ns) != VK_SUCCESS) { LOG("vkCreateSwapchainKHR failed\n"); return false; }
    if (g_swap) vkDestroySwapchainKHR(g_dev, g_swap, nullptr);
    g_swap = ns; g_swap_ext = e; g_swap_bad = false;
    uint32_t ni = 0; vkGetSwapchainImagesKHR(g_dev, g_swap, &ni, nullptr);
    g_swap_imgs.resize(ni); vkGetSwapchainImagesKHR(g_dev, g_swap, &ni, g_swap_imgs.data());
    LOG("swapchain %ux%u format %d, %u images, transform %#x (current %#x), present mode %d\n", e.width, e.height, f.format, ni,
        ci.preTransform, c.currentTransform, ci.presentMode);
    return true;
}
// records the blit of drawable d into an acquired swapchain image; returns false when there is no window / image
static bool swap_record(Slot *s, Drawable *d) {
    s->swap_img = -1;
    if (!swap_ensure()) return false;
    if (!s->acq) {
        VkSemaphoreCreateInfo sc = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        VK(vkCreateSemaphore(g_dev, &sc, nullptr, &s->acq)); VK(vkCreateSemaphore(g_dev, &sc, nullptr, &s->rel));
    }
    uint32_t idx;
    VkResult r = vkAcquireNextImageKHR(g_dev, g_swap, 1000000000ull, s->acq, VK_NULL_HANDLE, &idx);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) { g_swap_bad = true; return false; }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) { ONCE("vkAcquireNextImageKHR: %d\n", r); return false; }
    Tex *t = d->tex; VkImage si = g_swap_imgs[idx];
    barrier_img(s->cb, si, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    barrier_img(s->cb, t->img, t->aspect, t->rest, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    // letterbox: keep the drawable's aspect ratio
    double sx = (double)g_swap_ext.width / t->w, sy = (double)g_swap_ext.height / t->h, sc = sx < sy ? sx : sy;
    int32_t ow = (int32_t)(t->w * sc), oh = (int32_t)(t->h * sc), ox = ((int32_t)g_swap_ext.width - ow) / 2, oy = ((int32_t)g_swap_ext.height - oh) / 2;
    if (ow != (int32_t)g_swap_ext.width || oh != (int32_t)g_swap_ext.height) {
        VkClearColorValue black = {}; VkImageSubresourceRange rr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vkCmdClearColorImage(s->cb, si, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &rr);
    }
    VkImageBlit b = {};
    b.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }; b.srcOffsets[1] = { (int32_t)t->w, (int32_t)t->h, 1 };
    b.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }; b.dstOffsets[0] = { ox, oy, 0 }; b.dstOffsets[1] = { ox + ow, oy + oh, 1 };
    vkCmdBlitImage(s->cb, t->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, si, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_LINEAR);
    barrier_img(s->cb, t->img, t->aspect, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t->rest);
    barrier_img(s->cb, si, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    s->swap_img = (int)idx;
    return true;
}

static void cb_commit(id self, SEL _c) {
    U; Slot *s = SL(self);
    // optional frame capture: H2_DUMP=N writes every Nth presented frame (PPM) to H2_DUMP_DIR
    static int dumpn = getenv("H2_DUMP") ? atoi(getenv("H2_DUMP")) : 0;
    for (Drawable *d : s->presents) {
        int f = ++g_frames;
        if (f == 1) g_fps_t0 = now_s();
        if (f % 300 == 0) { double t = now_s(); LOG("frame %d, %.1f fps\n", f, 299 / (t - g_fps_t0)); g_fps_t0 = t; }
        if (dumpn > 0 && (f % dumpn) == 0) {
            Tex *t = d->tex; Mem m; VkDeviceSize n = t->w * t->h * 4;
            VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO }; bi.size = n; bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            VkBuffer b; VK(vkCreateBuffer(g_dev, &bi, nullptr, &b));
            VkMemoryRequirements r; vkGetBufferMemoryRequirements(g_dev, b, &r);
            VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO }; ai.allocationSize = r.size; ai.memoryTypeIndex = g_mt_read;
            VK(vkAllocateMemory(g_dev, &ai, nullptr, &m.m)); m.off = 0; VK(vkMapMemory(g_dev, m.m, 0, VK_WHOLE_SIZE, 0, (void **)&m.map));
            VK(vkBindBufferMemory(g_dev, b, m.m, 0));
            barrier_img(s->cb, t->img, t->aspect, t->rest, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            VkBufferImageCopy c = {}; c.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }; c.imageExtent = { (uint32_t)t->w, (uint32_t)t->h, 1 };
            vkCmdCopyImageToBuffer(s->cb, t->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b, 1, &c);
            barrier_img(s->cb, t->img, t->aspect, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t->rest);
            s->dumps.push_back({ b, m.map }); s->dumpmem.push_back(m); s->dumpframe.push_back(f);
        }
    }
    s->swap_img = -1;
    if (!s->presents.empty()) swap_record(s, s->presents.back());
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER }; mb.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(s->cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    VK(vkEndCommandBuffer(s->cb));
    VkCommandBuffer cbs[2]; uint32_t ncb = 0;
    std::lock_guard<std::mutex> ql(g_qlock);   // also orders init commands ahead of everything submitted later
    {
        std::lock_guard<std::mutex> l(g_initlock);
        if (g_initcb) { VK(vkEndCommandBuffer(g_initcb)); s->initcb = g_initcb; g_initcb = VK_NULL_HANDLE; cbs[ncb++] = s->initcb; }
    }
    cbs[ncb++] = s->cb;
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO }; si.commandBufferCount = ncb; si.pCommandBuffers = cbs;
    VkPipelineStageFlags ws = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    if (s->swap_img >= 0) { si.waitSemaphoreCount = 1; si.pWaitSemaphores = &s->acq; si.pWaitDstStageMask = &ws; si.signalSemaphoreCount = 1; si.pSignalSemaphores = &s->rel; }
    s->t0 = now_s(); s->committed = true;
    VK(vkQueueSubmit(g_queue, 1, &si, s->fence));
    g_submitted++;
    if (s->swap_img >= 0) {
        uint32_t idx = (uint32_t)s->swap_img;
        VkPresentInfoKHR pi = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
        pi.waitSemaphoreCount = 1; pi.pWaitSemaphores = &s->rel; pi.swapchainCount = 1; pi.pSwapchains = &g_swap; pi.pImageIndices = &idx;
        VkResult pr = vkQueuePresentKHR(g_queue, &pi);
        if (pr == VK_ERROR_OUT_OF_DATE_KHR) g_swap_bad = true;   // SUBOPTIMAL every frame on a portrait panel (compositor rotates): ignore
        else if (pr != VK_SUCCESS) ONCE("vkQueuePresentKHR: %d\n", pr);
    }
    {
        std::lock_guard<std::mutex> l(g_inflight_lk); g_inflight.push_back(s);
        static bool started; if (!started) { started = true; std::thread(complete_thread).detach(); }
    }
    g_inflight_cv.notify_one();
}
static void cb_wait(id self, SEL _c) { U; Slot *s = SL(self); std::unique_lock<std::mutex> l(s->lk); s->cv.wait(l, [s] { return s->done || !s->committed; }); }
static double cb_t0(id self, SEL _c) { U; return SL(self)->t0; }
static double cb_t1(id self, SEL _c) { U; return SL(self)->t1; }
static uint64_t cb_status(id self, SEL _c) { U; Slot *s = SL(self); return s->done ? 4 : s->committed ? 2 : 0; }
static void nop1(id, SEL _c, id a) { U; (void)a; }
static void nop2(id, SEL _c, id a, uint64_t b) { U; (void)a; (void)b; }
static void nop3(id, SEL _c, id a, uint64_t b, uint64_t c) { U; (void)a; (void)b; (void)c; }
static void nop0(id, SEL _c) { U; }

// ---- render encoder
static void re_pipe(id self, SEL _c, id p) { U; REnc *e = renc(self); Pipe *np = X<Pipe>(p); if (np != e->pipe) { e->pipe = np; e->desc_dirty[0] = e->desc_dirty[1] = e->vb_dirty = true; } }
static void re_dss(id self, SEL _c, id d) { U; REnc *e = renc(self); e->dss = X<DSS>(d); e->dss_dirty = true; }
static void re_cull(id self, SEL _c, uint64_t m) { U; REnc *e = renc(self); e->cull = (VkCullModeFlags)m; e->raster_dirty = true; }
static void re_wind(id self, SEL _c, uint64_t w) { U; REnc *e = renc(self); e->front = w ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE; e->raster_dirty = true; }
static void re_fill(id self, SEL _c, uint64_t f) { U; renc(self)->fill = (uint32_t)f; }
static void re_bias(id self, SEL _c, float b, float s, float c) { U; vkCmdSetDepthBias(renc(self)->cb, b, c, s); }
static void re_viewport(id self, SEL _c, const double *v) { U; set_viewport(renc(self), v[0], v[1], v[2], v[3], v[4], v[5]); }
static void re_scissor(id self, SEL _c, const uint64_t *r) {
    U; REnc *e = renc(self);
    VkRect2D sc = { { (int32_t)r[0], (int32_t)r[1] }, { (uint32_t)r[2], (uint32_t)r[3] } };
    if (sc.offset.x + sc.extent.width > e->w) sc.extent.width = e->w > (uint32_t)sc.offset.x ? e->w - sc.offset.x : 0;
    if (sc.offset.y + sc.extent.height > e->h) sc.extent.height = e->h > (uint32_t)sc.offset.y ? e->h - sc.offset.y : 0;
    vkCmdSetScissor(e->cb, 0, 1, &sc);
}
static void re_buf(REnc *e, int s, id b, uint64_t off, uint64_t i) {
    if (i >= 31) return;
    e->buf[s][i].b = X<Buf>(b); e->buf[s][i].off = off;
    e->desc_dirty[s] = true; if (!s) e->vb_dirty = true;
}
static void re_vbuf(id self, SEL _c, id b, uint64_t off, uint64_t i) { U; re_buf(renc(self), 0, b, off, i); }
static void re_fbuf(id self, SEL _c, id b, uint64_t off, uint64_t i) { U; re_buf(renc(self), 1, b, off, i); }
static void re_vtex(id self, SEL _c, id t, uint64_t i) { U; REnc *e = renc(self); if (i < 32) { e->tex[0][i] = X<Tex>(t); e->desc_dirty[0] = true; } }
static void re_ftex(id self, SEL _c, id t, uint64_t i) { U; REnc *e = renc(self); if (i < 32) { e->tex[1][i] = X<Tex>(t); e->desc_dirty[1] = true; } }
static void re_vsamp(id self, SEL _c, id t, uint64_t i) { U; REnc *e = renc(self); Samp *s = X<Samp>(t); if (i < 16) { e->samp[0][i] = s ? s->s : VK_NULL_HANDLE; e->desc_dirty[0] = true; } }
static void re_fsamp(id self, SEL _c, id t, uint64_t i) { U; REnc *e = renc(self); Samp *s = X<Samp>(t); if (i < 16) { e->samp[1][i] = s ? s->s : VK_NULL_HANDLE; e->desc_dirty[1] = true; } }
static void re_draw_idx(id self, SEL _c, uint64_t prim, uint64_t count, uint64_t itype, id ibuf, uint64_t ioff, uint64_t inst, int64_t basev, uint64_t basei) {
    U; REnc *e = renc(self);
    if (!e->pipe || !count || !inst) return;
    renc_flush(e, (uint32_t)prim);
    if (!e->bound) return;
    Buf *ib = X<Buf>(ibuf);
    vkCmdBindIndexBuffer(e->cb, ib->b, ioff, itype ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16);
    vkCmdDrawIndexed(e->cb, (uint32_t)count, (uint32_t)inst, 0, (int32_t)basev, (uint32_t)basei);
}
static void re_draw(id self, SEL _c, uint64_t prim, uint64_t start, uint64_t count, uint64_t inst, uint64_t basei) {
    U; REnc *e = renc(self);
    if (!e->pipe || !count || !inst) return;
    renc_flush(e, (uint32_t)prim);
    if (!e->bound) return;
    vkCmdDraw(e->cb, (uint32_t)count, (uint32_t)inst, (uint32_t)start, (uint32_t)basei);
}
static void re_draw3(id self, SEL _c, uint64_t prim, uint64_t start, uint64_t count) { re_draw(self, _c, prim, start, count, 1, 0); }
static void re_draw4(id self, SEL _c, uint64_t prim, uint64_t start, uint64_t count, uint64_t inst) { re_draw(self, _c, prim, start, count, inst, 0); }
static void re_end(id self, SEL _c) { U; REnc *e = renc(self); vkCmdEndRenderPass(e->cb); barrier_all(e->cb); }

// ---- blit encoder (outside render passes; every op is bracketed by layout transitions)
static Slot *benc_slot(id self) { return (Slot *)HDR(self)->ext; }
static void be_b2b(id self, SEL _c, id src, uint64_t so, id dst, uint64_t dof, uint64_t n) {
    U; Slot *s = benc_slot(self);
    VkBufferCopy c = { so, dof, n };
    if (n) vkCmdCopyBuffer(s->cb, X<Buf>(src)->b, X<Buf>(dst)->b, 1, &c);
    barrier_all(s->cb);
}
static void be_b2t(id self, SEL _c, id src, uint64_t so, uint64_t bpr, uint64_t bpi, const MTLSize *sz, id dst, uint64_t slice, uint64_t level,
                   const MTLOrigin *org, uint64_t opts) {
    U; (void)opts; Slot *s = benc_slot(self); Tex *t = X<Tex>(dst); Buf *b = X<Buf>(src);
    VkBufferImageCopy c = {};
    c.bufferOffset = so;
    c.bufferRowLength = t->f.bw > 1 ? (uint32_t)(bpr / t->f.bytes * t->f.bw) : (uint32_t)(bpr / t->f.bytes);
    c.bufferImageHeight = bpi && bpr ? (uint32_t)(bpi / bpr * t->f.bh) : 0;
    VkImageAspectFlags asp = t->f.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : t->f.stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    uint32_t mip = (uint32_t)(t->mip0 + level), layer = (uint32_t)(t->layer0 + slice);
    bool is3d = t->type == 7;
    c.imageSubresource = { asp, mip, is3d ? 0u : layer, 1 };
    c.imageOffset = { (int32_t)org->x, (int32_t)org->y, (int32_t)org->z };
    c.imageExtent = { (uint32_t)sz->w, (uint32_t)sz->h, (uint32_t)sz->d };
    // copies of whole compressed blocks may name a size past the mip edge: clamp to the mip size
    uint32_t mw = (uint32_t)((t->root->w >> mip) ? (t->root->w >> mip) : 1), mh = (uint32_t)((t->root->h >> mip) ? (t->root->h >> mip) : 1);
    if (c.imageOffset.x + c.imageExtent.width > mw) c.imageExtent.width = mw - c.imageOffset.x;
    if (c.imageOffset.y + c.imageExtent.height > mh) c.imageExtent.height = mh - c.imageOffset.y;
    barrier_img(s->cb, t->img, t->aspect, t->rest, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mip, 1, is3d ? 0 : layer, 1);
    vkCmdCopyBufferToImage(s->cb, b->b, t->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    barrier_img(s->cb, t->img, t->aspect, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, t->rest, mip, 1, is3d ? 0 : layer, 1);
}
static void be_t2b(id self, SEL _c, id src, uint64_t slice, uint64_t level, const MTLOrigin *org, const MTLSize *sz, id dst, uint64_t dof, uint64_t bpr, uint64_t bpi) {
    U; Slot *s = benc_slot(self); Tex *t = X<Tex>(src); Buf *b = X<Buf>(dst);
    VkBufferImageCopy c = {};
    c.bufferOffset = dof;
    c.bufferRowLength = t->f.bw > 1 ? (uint32_t)(bpr / t->f.bytes * t->f.bw) : (uint32_t)(bpr / t->f.bytes);
    c.bufferImageHeight = bpi && bpr ? (uint32_t)(bpi / bpr * t->f.bh) : 0;
    VkImageAspectFlags asp = t->f.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : t->f.stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    uint32_t mip = (uint32_t)(t->mip0 + level), layer = (uint32_t)(t->layer0 + slice);
    c.imageSubresource = { asp, mip, layer, 1 };
    c.imageOffset = { (int32_t)org->x, (int32_t)org->y, (int32_t)org->z };
    c.imageExtent = { (uint32_t)sz->w, (uint32_t)sz->h, (uint32_t)sz->d };
    barrier_img(s->cb, t->img, t->aspect, t->rest, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, mip, 1, layer, 1);
    vkCmdCopyImageToBuffer(s->cb, t->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b->b, 1, &c);
    barrier_img(s->cb, t->img, t->aspect, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t->rest, mip, 1, layer, 1);
}
static void be_end(id self, SEL _c) { U; barrier_all(benc_slot(self)->cb); }
static void ce_end(id self, SEL _c) { U; (void)self; }

// ---- CAMetalLayer / drawables (offscreen for now: frames can be dumped; the Android surface comes later)
static id layer_new(Cls *self, SEL _c) { U; id o = MSG(id, m0_alloc(self), "init"); return o; }
static Layer *LY(id self) {
    Layer *L = (Layer *)P(self, "_m0layer");
    if (!L) { L = new Layer(); m0_bagset(self, "_m0layer", (uint64_t)(uintptr_t)L); }
    return L;
}
static void layer_setsize(id self, SEL _c, double w, double h) { U; SD(self, "dw", w); SD(self, "dh", h); }
static CGSz layer_size(id self, SEL _c) { U; CGSz s = { PD(self, "dw", m0_screen_w()), PD(self, "dh", m0_screen_h()) }; return s; }
static void layer_setscale(id self, SEL _c, double s) { U; SD(self, "contentsScale", s); }
static double layer_scale(id self, SEL _c) { U; return PD(self, "contentsScale", 1.0); }
static uint64_t layer_pf(id self, SEL _c) { U; return P(self, "pixelFormat", 80); }
static id layer_device(id self, SEL _c) { U; return (id)P(self, "device", (uint64_t)(uintptr_t)g_device); }
static id layer_next(id self, SEL _c) {
    U; Layer *L = LY(self);
    uint64_t w = (uint64_t)PD(self, "dw", m0_screen_w()), h = (uint64_t)PD(self, "dh", m0_screen_h()), pf = P(self, "pixelFormat", 80);
    if (!w) w = m0_screen_w();
    if (!h) h = m0_screen_h();
    std::unique_lock<std::mutex> l(L->lk);
    if (w != L->w || h != L->h || pf != L->pf) {   // (re)create the ring; old images leak (rare: resize)
        for (int i = 0; i < 3; i++) {
            Drawable *d = new Drawable(); d->idx = i; d->layer = self;
            d->tex = make_tex(pf, 2, w, h, 1, 1, 1, 1, 4 | 1); d->texo = mk(C_texture, d->tex);
            d->self = mk(C_drawable, d);
            L->d[i] = d;
        }
        L->w = w; L->h = h; L->pf = pf;
        LOG("drawables: %llux%llu format %llu\n", (unsigned long long)w, (unsigned long long)h, (unsigned long long)pf);
    }
    // Metal lets a drawable be taken and never presented; only presented drawables are held (until the GPU is done)
    Drawable *d = nullptr;
    auto pick = [&] {
        for (int i = 0; i < 3; i++) { Drawable *c = L->d[(L->next + i) % 3]; if (!c->busy) { d = c; return true; } }
        return false;
    };
    if (!L->cv.wait_for(l, std::chrono::seconds(2), pick)) {
        LOG("nextDrawable waited 2 s; drawables:\n");
        for (int i = 0; i < 3; i++) { Drawable *c = L->d[i]; Slot *q = c->slot;
            LOG("  d%d busy %d slot %p committed %d done %d npresents %zu\n", i, c->busy, (void *)q, q ? q->committed : -1, q ? q->done : -1, q ? q->presents.size() : 0); }
        { std::lock_guard<std::mutex> g(g_inflight_lk); LOG("  in flight: %zu\n", g_inflight.size()); }
        L->cv.wait(l, pick);
    }
    L->next = (d->idx + 1) % 3;
    return d->self;
}
static id dr_texture(id self, SEL _c) { U; return X<Drawable>(self)->texo; }
static id dr_layer(id self, SEL _c) { U; return X<Drawable>(self)->layer; }

// ===================================================================== C entry points
static id f_default_device(void) { vk_init(); return g_device; }
static id f_all_devices(void) { vk_init(); id a = m0_arr_new(); m0_arr_add(a, g_device); return a; }
static id f_display_device(uint32_t d) { (void)d; vk_init(); return g_device; }
static uint32_t f_main_display(void) { return 1; }
static int f_online_displays(uint32_t max, uint32_t *ids, uint32_t *n) { if (ids && max) ids[0] = 1; if (n) *n = 1; return 0; }
static id g_mode;
static id f_copy_mode(uint32_t d) { (void)d; return g_mode; }
static id f_all_modes(uint32_t d, id opts) { (void)d; (void)opts; id a = m0_arr_new(); m0_arr_add(a, g_mode); return a; }
static uint64_t f_mode_w(id m) { (void)m; return (uint64_t)m0_screen_w(); }
static uint64_t f_mode_h(id m) { (void)m; return (uint64_t)m0_screen_h(); }
static double f_mode_hz(id m) { (void)m; return 60.0; }
static void f_mode_release(id m) { (void)m; }
static CGSz f_screen_mm(uint32_t d) { (void)d; CGSz s = { 140, 79 }; return s; }
static int f_warp(double x, double y) { (void)x; (void)y; return 0; }

// IOKit registry (GPU description queries): no matches
static id f_io_match(uint64_t regid) { (void)regid; return m0_dict_new(); }
static int f_io_services(uint32_t port, id match, uint32_t *it) { (void)port; (void)match; if (it) *it = 0; return 0; }
static uint32_t f_io_next(uint32_t it) { (void)it; return 0; }
static int f_io_release(uint32_t o) { (void)o; return 0; }
static int f_io_props(uint32_t e, id *props, void *alloc, uint32_t opts) { (void)e; (void)alloc; (void)opts; if (props) *props = nullptr; return 1; }
// Steam: not available on Android. SteamAPI_InitFlat-style init reports "no Steam client" (ESteamAPIInitResult 2).
static int f_steam_init(const char *versions, char *err) { (void)versions; if (err) strcpy(err, "Steam is not available (Android)"); return 2; }
struct SteamCtxInit { void (*fn)(void *); uintptr_t counter; char ctx[8]; };
static void *f_steam_ctx(SteamCtxInit *d) { return d->ctx; }   // interfaces stay NULL
static void *f_steam_iface(int user, const char *ver) { (void)user; ONCE("Steam interface %s requested -> NULL\n", ver ? ver : "?"); return nullptr; }
static int f_steam_user(void) { return 0; }
static void f_steam_void(void *a) { (void)a; }
static uint8_t g_cgpointzero[16];
static id g_dup_modes_key;
void *m0_mtl_data(const char *sym) {
    if (!strcmp(sym, "_CGPointZero")) return g_cgpointzero;
    if (!strcmp(sym, "_kCGDisplayShowDuplicateLowResolutionModes")) return &g_dup_modes_key;
    return nullptr;
}

#define S(n, f) { n, (void *)(f) }
extern "C" const struct m0_shim m0_mtl_shims[] = {
    S("_MTLCreateSystemDefaultDevice", f_default_device), S("_MTLCopyAllDevices", f_all_devices),
    S("_CGDirectDisplayCopyCurrentMetalDevice", f_display_device), S("_CGMainDisplayID", f_main_display),
    S("_CGGetOnlineDisplayList", f_online_displays), S("_CGDisplayCopyDisplayMode", f_copy_mode),
    S("_CGDisplayCopyAllDisplayModes", f_all_modes), S("_CGDisplayModeGetPixelWidth", f_mode_w),
    S("_CGDisplayModeGetPixelHeight", f_mode_h), S("_CGDisplayModeGetRefreshRate", f_mode_hz),
    S("_CGDisplayModeRelease", f_mode_release), S("_CGDisplayScreenSize", f_screen_mm),
    S("_CGWarpMouseCursorPosition", f_warp), S("_IORegistryEntryIDMatching", f_io_match), S("_IOServiceGetMatchingServices", f_io_services),
    S("_SteamInternal_SteamAPI_Init", f_steam_init), S("_SteamInternal_ContextInit", f_steam_ctx),
    S("_SteamInternal_FindOrCreateUserInterface", f_steam_iface), S("_SteamAPI_GetHSteamUser", f_steam_user),
    S("_SteamAPI_RegisterCallback", f_steam_void), S("_SteamAPI_UnregisterCallback", f_steam_void), S("_SteamAPI_RunCallbacks", f_steam_void),
    S("_SteamAPI_Shutdown", f_steam_void),
    S("_IOIteratorNext", f_io_next), S("_IOObjectRelease", f_io_release), S("_IORegistryEntryCreateCFProperties", f_io_props), S("_dispatch_data_create", d_dispatch_data_create),
    { nullptr, nullptr }
};

// ===================================================================== registration
#define IM(c, s, f) m0_objc_addm(c, s, (void *)(f))
#define CM(c, s, f) m0_objc_addc(c, s, (void *)(f))
static Cls *D(const char *n) { return m0_objc_define(n, "NSObject", 8); }
static Cls *BAG(const char *n) { Cls *c = m0_objc_class(n); m0_objc_bag(c); return c; }

#include <sys/mman.h>
static id m0_rc_retain_m(id self, SEL _c) { (void)_c; return m0_rc_retain(self); }
static void m0_rc_release_m(id self, SEL _c) { (void)_c; m0_rc_release(self); }
static id m0_autorelease_m(id self, SEL _c) { (void)_c; return m0_autorelease(self); }
extern "C" void m0_mtl_init(void) {
    // debug: M0_BRK=addr[,addr] plants brk #0x77 at image addresses (the crash handler then shows the registers there)
    if (const char *b = getenv("M0_BRK")) {
        for (const char *q = b; q && *q; q = strchr(q, ',') ? strchr(q, ',') + 1 : nullptr) {
            uintptr_t a = strtoull(q, nullptr, 16);
            mprotect((void *)(a & ~0xfffull), 8192, PROT_READ | PROT_WRITE | PROT_EXEC);
            *(uint32_t *)a = 0xd4200000u | (0x77u << 5);
            __builtin___clear_cache((char *)a, (char *)a + 4);
            LOG("brk planted at %#lx\n", (unsigned long)a);
        }
    }
    C_device = D("M0MTLDevice"); C_buffer = D("M0MTLBuffer"); C_texture = D("M0MTLTexture"); C_sampler = D("M0MTLSamplerState");
    C_library = D("M0MTLLibrary"); C_function = D("M0MTLFunction"); C_pipeline = D("M0MTLRenderPipelineState"); C_dss = D("M0MTLDepthStencilState");
    C_queue = D("M0MTLCommandQueue"); C_cmdbuf = D("M0MTLCommandBuffer"); C_renc = D("M0MTLRenderCommandEncoder"); C_benc = D("M0MTLBlitCommandEncoder");
    C_cenc = D("M0MTLComputeCommandEncoder"); C_drawable = D("M0CAMetalDrawable"); C_mtlarray = D("M0MTLArray"); C_cpipe = D("M0MTLComputePipelineState");
    C_heap = BAG("M0MTLHeap"); C_fence = BAG("M0MTLFence"); C_arg = BAG("MTLArgument"); C_vattr = BAG("MTLVertexAttribute");
    C_refl = BAG("MTLRenderPipelineReflection"); C_struct = BAG("MTLStructType"); C_ptrtype = BAG("MTLPointerType"); C_dummy = BAG("M0MTLDummy");
    C_member = BAG("MTLStructMember"); C_arrtype = BAG("MTLArrayType");
    g_device = m0_alloc(C_device);
    g_mode = m0_alloc(BAG("M0CGDisplayMode"));

    Cls *c = C_device;
    IM(c, "name", dev_name); IM(c, "registryID", dev_registry); IM(c, "recommendedMaxWorkingSetSize", dev_wset); IM(c, "isLowPower", dev_no);
    IM(c, "isHeadless", dev_no); IM(c, "isRemovable", dev_no); IM(c, "hasUnifiedMemory", dev_yes);
    IM(c, "isDepth24Stencil8PixelFormatSupported", dev_yes); IM(c, "argumentBuffersSupport", dev_no); IM(c, "readWriteTextureSupport", dev_no);
    IM(c, "areRasterOrderGroupsSupported", dev_no); IM(c, "supportsFeatureSet:", dev_feature); IM(c, "supportsFamily:", dev_family);
    IM(c, "maxAvailableSizeWithAlignment:", dev_maxavail); IM(c, "heapBufferSizeAndAlignWithLength:options:", dev_heapbuf);
    IM(c, "heapTextureSizeAndAlignWithDescriptor:", dev_heaptex); IM(c, "newCommandQueue", dev_newqueue);
    IM(c, "newCommandQueueWithMaxCommandBufferCount:", dev_newqueue1); IM(c, "newBufferWithLength:options:", dev_newbuf);
    IM(c, "newTextureWithDescriptor:", dev_newtex); IM(c, "newSamplerStateWithDescriptor:", dev_newsamp);
    IM(c, "newDepthStencilStateWithDescriptor:", dev_newdss); IM(c, "newLibraryWithData:error:", dev_newlib);
    IM(c, "newLibraryWithSource:options:error:", dev_newlibsrc); IM(c, "newRenderPipelineStateWithDescriptor:options:reflection:error:", dev_newrpso);
    IM(c, "newComputePipelineStateWithFunction:error:", dev_newcpso); IM(c, "newComputePipelineStateWithDescriptor:options:reflection:error:", dev_newcpso2);
    IM(c, "newHeapWithDescriptor:", dev_newheap); IM(c, "newFence", dev_newdummy); IM(c, "newEvent", dev_newdummy);
    IM(c, "newArgumentEncoderWithArguments:", dev_newargenc); IM(c, "newIndirectCommandBufferWithDescriptor:maxCommandCount:options:", dev_newicb);

    c = C_heap;
    IM(c, "newBufferWithLength:options:", heap_newbuf); IM(c, "newBufferWithLength:options:offset:", heap_newbuf_off);
    IM(c, "newTextureWithDescriptor:", dev_newtex); IM(c, "newTextureWithDescriptor:offset:", heap_newtex_off);
    IM(c, "maxAvailableSizeWithAlignment:", heap_maxavail); IM(c, "setPurgeableState:", res_purge);

    c = C_buffer;
    if (!getenv("H2_NO_BUFFER_FREE")) {
        m0_objc_set_dealloc(C_buffer, buf_dealloc);
        IM(c, "retain", m0_rc_retain_m); IM(c, "release", m0_rc_release_m); IM(c, "autorelease", m0_autorelease_m);
    }
    IM(c, "contents", buf_contents); IM(c, "length", buf_length); IM(c, "allocatedSize", buf_length); IM(c, "storageMode", buf_storage);
    IM(c, "setPurgeableState:", res_purge); IM(c, "didModifyRange:", nop2);
    c = C_texture;
    IM(c, "width", tex_width); IM(c, "height", tex_height); IM(c, "depth", tex_depth); IM(c, "pixelFormat", tex_pf); IM(c, "textureType", tex_type);
    IM(c, "mipmapLevelCount", tex_mips); IM(c, "sampleCount", tex_samples); IM(c, "usage", tex_usage); IM(c, "arrayLength", tex_layers);
    IM(c, "storageMode", tex_storage); IM(c, "setPurgeableState:", res_purge);
    IM(c, "newTextureViewWithPixelFormat:textureType:levels:slices:", tex_view);
    c = C_library; IM(c, "newFunctionWithName:", lib_func);
    c = C_function;
    IM(c, "name", fn_name); IM(c, "vertexAttributes", fn_vattrs); IM(c, "functionType", fn_type); IM(c, "patchType", fn_zero);
    IM(c, "patchControlPointCount", fn_zero);
    c = C_cpipe; IM(c, "threadExecutionWidth", dev_maxavail); IM(c, "maxTotalThreadsPerThreadgroup", dev_maxavail);

    // descriptors
    c = BAG("MTLRenderPassDescriptor");
    if (!getenv("H2_NO_RPD_FREE")) { m0_objc_set_dealloc(c, rpd_dealloc); IM(c, "retain", m0_rc_retain_m); IM(c, "release", m0_rc_release_m); IM(c, "autorelease", m0_autorelease_m); }
    CM(c, "renderPassDescriptor", rpd_new); IM(c, "colorAttachments", rpd_colors); IM(c, "depthAttachment", rpd_depth); IM(c, "stencilAttachment", rpd_stencil);
    c = BAG("MTLRenderPassColorAttachmentDescriptor"); IM(c, "setClearColor:", ca_clearcolor);
    c = BAG("MTLRenderPassDepthAttachmentDescriptor"); IM(c, "setClearDepth:", da_cleardepth);
    BAG("MTLRenderPassStencilAttachmentDescriptor");
    c = BAG("MTLRenderPipelineDescriptor"); IM(c, "colorAttachments", pd_colors); IM(c, "vertexDescriptor", pd_vdesc);
    BAG("MTLRenderPipelineColorAttachmentDescriptor");
    c = BAG("MTLVertexDescriptor"); CM(c, "vertexDescriptor", rpd_new); IM(c, "attributes", vd_attrs); IM(c, "layouts", vd_layouts);
    BAG("MTLVertexAttributeDescriptor"); BAG("MTLVertexBufferLayoutDescriptor");
    c = BAG("MTLDepthStencilDescriptor"); IM(c, "frontFaceStencil", dsd_front); IM(c, "backFaceStencil", dsd_back);
    BAG("MTLStencilDescriptor");
    c = BAG("MTLSamplerDescriptor"); IM(c, "setLodMinClamp:", sd_lodmin); IM(c, "setLodMaxClamp:", sd_lodmax);
    BAG("MTLTextureDescriptor"); BAG("MTLHeapDescriptor"); BAG("MTLComputePipelineDescriptor"); BAG("MTLArgumentDescriptor");
    BAG("MTLIndirectCommandBufferDescriptor");
    c = C_mtlarray; IM(c, "objectAtIndexedSubscript:", marr_get); IM(c, "setObject:atIndexedSubscript:", marr_set);

    c = C_queue; IM(c, "commandBuffer", q_cmdbuf); IM(c, "commandBufferWithUnretainedReferences", q_cmdbuf);
    c = C_cmdbuf;
    IM(c, "renderCommandEncoderWithDescriptor:", cb_renc); IM(c, "blitCommandEncoder", cb_benc); IM(c, "computeCommandEncoder", cb_cenc);
    IM(c, "presentDrawable:", cb_present); IM(c, "addCompletedHandler:", cb_handler); IM(c, "addScheduledHandler:", cb_handler);
    IM(c, "commit", cb_commit); IM(c, "waitUntilCompleted", cb_wait); IM(c, "waitUntilScheduled", nop0); IM(c, "GPUStartTime", cb_t0); IM(c, "GPUEndTime", cb_t1);
    IM(c, "status", cb_status); IM(c, "encodeSignalEvent:value:", nop2); IM(c, "encodeWaitForEvent:value:", nop2); IM(c, "enqueue", nop0);
    IM(c, "error", fn_zero);
    c = C_renc;
    IM(c, "setRenderPipelineState:", re_pipe); IM(c, "setDepthStencilState:", re_dss); IM(c, "setCullMode:", re_cull);
    IM(c, "setFrontFacingWinding:", re_wind); IM(c, "setTriangleFillMode:", re_fill); IM(c, "setDepthClipMode:", nop1);
    IM(c, "setDepthBias:slopeScale:clamp:", re_bias); IM(c, "setViewport:", re_viewport); IM(c, "setScissorRect:", re_scissor);
    IM(c, "setVertexBuffer:offset:atIndex:", re_vbuf); IM(c, "setFragmentBuffer:offset:atIndex:", re_fbuf);
    IM(c, "setVertexTexture:atIndex:", re_vtex); IM(c, "setFragmentTexture:atIndex:", re_ftex);
    IM(c, "setVertexSamplerState:atIndex:", re_vsamp); IM(c, "setFragmentSamplerState:atIndex:", re_fsamp);
    IM(c, "drawIndexedPrimitives:indexCount:indexType:indexBuffer:indexBufferOffset:instanceCount:baseVertex:baseInstance:", re_draw_idx);
    IM(c, "drawPrimitives:vertexStart:vertexCount:instanceCount:baseInstance:", re_draw);
    IM(c, "drawPrimitives:vertexStart:vertexCount:instanceCount:", re_draw4); IM(c, "drawPrimitives:vertexStart:vertexCount:", re_draw3);
    IM(c, "useResources:count:usage:", nop3); IM(c, "useHeaps:count:", nop2); IM(c, "useResource:usage:", nop2); IM(c, "useHeap:", nop1);
    IM(c, "updateFence:afterStages:", nop2); IM(c, "waitForFence:beforeStages:", nop2); IM(c, "endEncoding", re_end);
    IM(c, "setTessellationFactorBuffer:offset:instanceStride:", nop3);
    c = C_benc;
    IM(c, "copyFromBuffer:sourceOffset:toBuffer:destinationOffset:size:", be_b2b);
    IM(c, "copyFromBuffer:sourceOffset:sourceBytesPerRow:sourceBytesPerImage:sourceSize:toTexture:destinationSlice:destinationLevel:destinationOrigin:options:", be_b2t);
    IM(c, "copyFromBuffer:sourceOffset:sourceBytesPerRow:sourceBytesPerImage:sourceSize:toTexture:destinationSlice:destinationLevel:destinationOrigin:", be_b2t);
    IM(c, "copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:toBuffer:destinationOffset:destinationBytesPerRow:destinationBytesPerImage:", be_t2b);
    IM(c, "updateFence:", nop1); IM(c, "waitForFence:", nop1); IM(c, "endEncoding", be_end);
    c = C_cenc;
    IM(c, "setComputePipelineState:", nop1); IM(c, "setBuffer:offset:atIndex:", nop3); IM(c, "setTexture:atIndex:", nop2);
    IM(c, "setSamplerState:atIndex:", nop2); IM(c, "useResources:count:usage:", nop3); IM(c, "useHeaps:count:", nop2);
    IM(c, "updateFence:", nop1); IM(c, "waitForFence:", nop1); IM(c, "endEncoding", ce_end);

    c = BAG("CAMetalLayer");
    CM(c, "layer", layer_new); IM(c, "setDrawableSize:", layer_setsize); IM(c, "drawableSize", layer_size);
    IM(c, "setContentsScale:", layer_setscale); IM(c, "contentsScale", layer_scale); IM(c, "pixelFormat", layer_pf);
    IM(c, "device", layer_device); IM(c, "nextDrawable", layer_next);
    c = C_drawable; IM(c, "texture", dr_texture); IM(c, "layer", dr_layer); IM(c, "present", nop0);
}

// dummies for unbound slots (created with the device)
static void make_dummies(void) {
    g_dummy_buf = new_buffer(65536, 0);
    memset(X<Buf>(g_dummy_buf)->m.map, 0, 65536);
    g_dummy_tex[0] = mk(C_texture, make_tex(70, 2, 4, 4, 1, 1, 1, 1, 1));
    VkSamplerCreateInfo si = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO }; si.magFilter = si.minFilter = VK_FILTER_LINEAR; si.maxLod = 1000;
    VK(vkCreateSampler(g_dev, &si, nullptr, &g_dummy_samp));
}
