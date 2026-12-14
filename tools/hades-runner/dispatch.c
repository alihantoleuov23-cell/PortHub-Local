// Resolve only signatures supported by the integer/pointer Box64 bridge.
// The guest loader also queries optional commands, which must remain NULL
// when the driver doesn't expose them.
#include "shim.h"
#include "wsi.h"
#include <unistd.h>
#include <pthread.h>
#include <time.h>

static pthread_mutex_t frame_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t frame_ready = PTHREAD_COND_INITIALIZER;
static int paused;
void render_pause(int pause)
{
    pthread_mutex_lock(&frame_lock);
    paused = pause;
    if (!pause) pthread_cond_signal(&frame_ready);
    pthread_mutex_unlock(&frame_lock);
}

static void missing(void *emu, void *data)
{
    (void)emu;
    fprintf(stderr, "[hades] renderer needs %s\n", (char *)data);
    _Exit(14);
}
static void *resolve(const char *name);
static void *instance_proc(VkInstance instance, const char *name);
static void *device_proc(VkDevice device, const char *name);

// Hades supplies no cache during shader warmup. Keep one in the private
// Android files directory and discard it on GPU or driver changes.
static VkPipelineCache warm_cache;
static VkDevice warm_device;
static char cache_path[96];
enum { CACHE_LIMIT = 64 << 20 };
static void open_cache(VkDevice device, const VkPhysicalDeviceProperties *gpu)
{
    snprintf(cache_path, sizeof cache_path, "pipelines-%x-%x-%x.bin",
             gpu->vendorID, gpu->deviceID, gpu->driverVersion);
    VkPipelineCacheCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };
    FILE *file = fopen(cache_path, "rb");
    void *data = NULL;
    if (file) {
        long size = fseek(file, 0, SEEK_END) ? -1 : ftell(file);
        rewind(file);
        if (size >= 32 && size <= CACHE_LIMIT && (data = malloc(size)) &&
            fread(data, 1, size, file) == (size_t)size &&
            !memcmp((char *)data + 16, gpu->pipelineCacheUUID, VK_UUID_SIZE)) {
            ci.initialDataSize = size;
            ci.pInitialData = data;
        }
        fclose(file);
    }
    if (vkCreatePipelineCache(device, &ci, NULL, &warm_cache) == VK_SUCCESS) {
        warm_device = device;
        fprintf(stderr, "[hades] reused %zu pipeline bytes\n", ci.initialDataSize);
    } else warm_cache = VK_NULL_HANDLE;
    free(data);
}
static void save_cache(void)
{
    size_t n = 0;
    if (!warm_cache || vkGetPipelineCacheData(warm_device, warm_cache, &n, NULL) ||
        n <= 32 || n > CACHE_LIMIT) return;
    void *data = malloc(n);
    if (!data) return;
    if (vkGetPipelineCacheData(warm_device, warm_cache, &n, data) == VK_SUCCESS) {
        FILE *f = fopen("pipelines.tmp", "wb");
        if (f) {
            int ok = fwrite(data, 1, n, f) == n;
            if (!fclose(f) && ok) rename("pipelines.tmp", cache_path);
            else unlink("pipelines.tmp");
        }
    }
    free(data);
}
static void drop_device(VkDevice d, const void *guest)
{
    (void)guest;
    if (d == warm_device) {
        vkDestroyPipelineCache(d, warm_cache, NULL);
        warm_device = VK_NULL_HANDLE;
        warm_cache = VK_NULL_HANDLE;
    }
    vkDestroyDevice(d, NULL);
}

static VkResult create_device(VkPhysicalDevice gpu, const VkDeviceCreateInfo *info,
                              const VkAllocationCallbacks *guest, VkDevice *out)
{
    (void)guest;
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    VkResult r = vkCreateDevice(gpu, info, NULL, out);
    if (r == VK_SUCCESS && !warm_device) open_cache(*out, &props);
    fprintf(stderr, "[hades] engine vkCreateDevice on %s returned %d\n", props.deviceName, r);
    return r;
}

static VkResult create_instance(const VkInstanceCreateInfo *in, const VkAllocationCallbacks *a, VkInstance *out)
{
    VkInstanceCreateInfo info = *in;
    for (const VkBaseInStructure *p = info.pNext; p; p = p->pNext) {
        fprintf(stderr, "[hades] instance chain %u\n", p->sType);
        if (p->sType != VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT &&
            p->sType != VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT &&
            p->sType != VK_STRUCTURE_TYPE_DEBUG_REPORT_CALLBACK_CREATE_INFO_EXT) break;
        info.pNext = p->pNext;
    }
    VkResult result = hades_instance(&info, a, out);
    fprintf(stderr, "[hades] engine vkCreateInstance returned %d\n", result);
    if (result != VK_SUCCESS) _Exit(13);
    return result;
}

static VkBool32 report(VkDebugReportFlagsEXT flags, VkDebugReportObjectTypeEXT type,
                       uint64_t object, size_t location, int32_t code,
                       const char *layer, const char *message, void *user)
{
    (void)flags; (void)type; (void)object; (void)location; (void)code; (void)user;
    fprintf(stderr, "[vulkan] %s: %s\n", layer, message);
    return VK_FALSE;
}
static VkResult create_report(VkInstance instance, const VkDebugReportCallbackCreateInfoEXT *in,
                              const VkAllocationCallbacks *guest, VkDebugReportCallbackEXT *out)
{
    (void)guest;
    PFN_vkCreateDebugReportCallbackEXT fn = (PFN_vkCreateDebugReportCallbackEXT)
        vkGetInstanceProcAddr(instance, "vkCreateDebugReportCallbackEXT");
    VkDebugReportCallbackCreateInfoEXT info = {
        .sType = VK_STRUCTURE_TYPE_DEBUG_REPORT_CALLBACK_CREATE_INFO_EXT,
        .flags = in->flags, .pfnCallback = report
    };
    return fn ? fn(instance, &info, NULL, out) : VK_ERROR_EXTENSION_NOT_PRESENT;
}

// Allocation callbacks contain guest code. Always use matching native
// allocation and destruction, even when the game supplies a custom allocator.
#define OBJECTS(X) X(Buffer) X(BufferView) X(CommandPool) X(DescriptorPool) \
    X(DescriptorSetLayout) X(DescriptorUpdateTemplate) X(Event) X(Fence) X(Framebuffer) X(Image) \
    X(PipelineCache) X(PipelineLayout) X(QueryPool) X(Sampler) \
    X(Semaphore) X(ShaderModule)
#define OBJECT(type) \
static VkResult make_##type(VkDevice d, const Vk##type##CreateInfo *ci, const void *a, Vk##type *out) \
{ (void)a; return vkCreate##type(d, ci, NULL, out); } \
static void drop_##type(VkDevice d, Vk##type obj, const void *a) \
{ (void)a; vkDestroy##type(d, obj, NULL); }
OBJECTS(OBJECT)
// Desktop renderers may rely on color attachments surviving the end of
// the pass. Tile GPUs discard them when the store operation is DONT_CARE.
static VkResult make_pass(VkDevice d, const VkRenderPassCreateInfo *ci, const void *a, VkRenderPass *out)
{
    (void)a;
    VkRenderPassCreateInfo copy = *ci;
    VkAttachmentDescription desc[16];
    if (ci->attachmentCount > 16) return VK_ERROR_TOO_MANY_OBJECTS;
    for (u32 i = 0; i < ci->attachmentCount; ++i) {
        desc[i] = ci->pAttachments[i];
        if (desc[i].format == VK_FORMAT_B8G8R8A8_UNORM) desc[i].format = VK_FORMAT_R8G8B8A8_UNORM;
        if (desc[i].format < VK_FORMAT_D16_UNORM)
            desc[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    }
    copy.pAttachments = desc;
    return vkCreateRenderPass(d, &copy, NULL, out);
}
static void drop_pass(VkDevice d, VkRenderPass pass, const void *a)
{ (void)a; vkDestroyRenderPass(d, pass, NULL); }
static VkResult allocate(VkDevice d, const VkMemoryAllocateInfo *i, const void *a, VkDeviceMemory *m)
{ (void)a; return vkAllocateMemory(d, i, NULL, m); }
static void deallocate(VkDevice d, VkDeviceMemory m, const void *a)
{ (void)a; vkFreeMemory(d, m, NULL); }
static VkResult make_swap(VkDevice d, const VkSwapchainCreateInfoKHR *ci, const void *a, VkSwapchainKHR *out)
{
    (void)a;
    VkSwapchainCreateInfoKHR local = *ci;
    local.imageFormat = VK_FORMAT_R8G8B8A8_UNORM;
    local.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    fprintf(stderr, "[hades] swap format %u, transform %u alpha %u\n", ci->imageFormat, ci->preTransform, ci->compositeAlpha);
    local.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    VkResult r = vkCreateSwapchainKHR(d, &local, NULL, out);
    fprintf(stderr, "[hades] swapchain %ux%u result %d\n", ci->imageExtent.width, ci->imageExtent.height, r);
    return r;
}
static VkImage back[16];
static unsigned back_count;
static VkResult make_view(VkDevice d, const VkImageViewCreateInfo *ci, const void *a, VkImageView *out)
{
    (void)a;
    VkImageViewCreateInfo copy = *ci;
    for (unsigned i=0; i<back_count; ++i)
        if (ci->image == back[i]) {
            fprintf(stderr,"[hades] backbuffer view %u format %d\n",i,ci->format);
            copy.format = VK_FORMAT_R8G8B8A8_UNORM;
        }
    return vkCreateImageView(d, &copy, NULL, out);
}
static void drop_view(VkDevice d, VkImageView v, const void *a)
{ (void)a; vkDestroyImageView(d,v,NULL); }
static VkResult swap_images(VkDevice d, VkSwapchainKHR swap, u32 *count, VkImage *images)
{
    uint32_t requested = images ? *count : 0;
    VkResult result = vkGetSwapchainImagesKHR(d, swap, count, images);
    if (images && *count <= 16) {
        back_count = *count;
        memcpy(back, images, back_count * sizeof *back);
    }
    fprintf(stderr, "[hades] swap images request %u, got %u, result %d\n", requested, *count, result);
    return result;
}
static VkResult pipelines(VkDevice d, VkPipelineCache cache, u32 n,
                          const VkGraphicsPipelineCreateInfo *infos, const void *a, VkPipeline *out)
{
    (void)a;
    if (!cache && d == warm_device) cache = warm_cache;
    return vkCreateGraphicsPipelines(d, cache, n, infos, NULL, out);
}
// A landscape SurfaceView on a portrait-native display can remain
// suboptimal for its entire lifetime. Its images are still presentable.
static VkResult acquire(VkDevice d, VkSwapchainKHR swap, u64 delay,
                        VkSemaphore semaphore, VkFence fence, u32 *index)
{
    pthread_mutex_lock(&frame_lock);
    while (paused) pthread_cond_wait(&frame_ready, &frame_lock);
    pthread_mutex_unlock(&frame_lock);
    VkResult r = vkAcquireNextImageKHR(d, swap, delay, semaphore, fence, index);
    return r == VK_SUBOPTIMAL_KHR ? VK_SUCCESS : r;
}
static unsigned draws;
static void draw(VkCommandBuffer c, u32 n, u32 instances, u32 first, int offset, u32 first_instance)
{
    __atomic_add_fetch(&draws, 1, __ATOMIC_RELAXED);
    vkCmdDrawIndexed(c, n, instances, first, offset, first_instance);
}
void input_frame(void);
static VkResult present(VkQueue q, const VkPresentInfoKHR *info)
{
    static unsigned frames;
    static struct timespec start;
    VkResult r = vkQueuePresentKHR(q, info);
    input_frame();
    if (frames == 0) save_cache();
    if (frames % 300 == 0) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        double seconds = (now.tv_sec - start.tv_sec) + (now.tv_nsec - start.tv_nsec) / 1e9;
        if (frames && seconds > 0) fprintf(stderr, "[hades] 300 frames at %.1f fps\n", 300 / seconds);
        start = now;
    }
    if (++frames <= 3 || !(frames % 300))
        fprintf(stderr, "[hades] presentation %u returned %d, %u indexed draws\n", frames, r,
                __atomic_load_n(&draws, __ATOMIC_RELAXED));
    return r == VK_SUBOPTIMAL_KHR ? VK_SUCCESS : r;
}
static void drop_pipeline(VkDevice d, VkPipeline p, const void *a)
{ (void)a; vkDestroyPipeline(d, p, NULL); }
static void drop_swap(VkDevice d, VkSwapchainKHR s, const void *a)
{ (void)a; vkDestroySwapchainKHR(d, s, NULL); }

#define ENTRY(n, f) {{"vulkan-1.dll", #n, (void *)(f), 0}, NULL}
#define DIRECT(n) ENTRY(n, n)
static struct { bx_import_t im; void *bridge; } commands[] = {
    ENTRY(vkCreateDebugReportCallbackEXT, create_report),
    ENTRY(vkGetPhysicalDeviceFeatures2KHR, vkGetPhysicalDeviceFeatures2),
    ENTRY(vkGetPhysicalDeviceProperties2KHR, vkGetPhysicalDeviceProperties2),
    ENTRY(vkGetPhysicalDeviceMemoryProperties2KHR, vkGetPhysicalDeviceMemoryProperties2),
    ENTRY(vkGetPhysicalDeviceFormatProperties2KHR, vkGetPhysicalDeviceFormatProperties2),
    ENTRY(vkGetPhysicalDeviceQueueFamilyProperties2KHR, vkGetPhysicalDeviceQueueFamilyProperties2),
    ENTRY(vkCreateInstance, create_instance),
    ENTRY(vkGetInstanceProcAddr, instance_proc),
    ENTRY(vkGetDeviceProcAddr, device_proc),
    DIRECT(vkEnumerateInstanceVersion),
    DIRECT(vkEnumerateInstanceLayerProperties),
    DIRECT(vkEnumeratePhysicalDevices),
    DIRECT(vkEnumerateDeviceExtensionProperties),
    DIRECT(vkEnumerateDeviceLayerProperties),
    DIRECT(vkGetPhysicalDeviceFeatures),
    DIRECT(vkGetPhysicalDeviceProperties),
    DIRECT(vkGetPhysicalDeviceFormatProperties),
    DIRECT(vkGetPhysicalDeviceImageFormatProperties),
    DIRECT(vkGetPhysicalDeviceMemoryProperties),
    DIRECT(vkGetPhysicalDeviceQueueFamilyProperties),
    DIRECT(vkGetPhysicalDeviceSparseImageFormatProperties),
    DIRECT(vkEnumeratePhysicalDeviceGroups),
    DIRECT(vkGetPhysicalDeviceFeatures2),
    DIRECT(vkGetPhysicalDeviceProperties2),
    DIRECT(vkGetPhysicalDeviceFormatProperties2),
    DIRECT(vkGetPhysicalDeviceImageFormatProperties2),
    DIRECT(vkGetPhysicalDeviceMemoryProperties2),
    DIRECT(vkGetPhysicalDeviceQueueFamilyProperties2),
    DIRECT(vkGetPhysicalDeviceSparseImageFormatProperties2),
    ENTRY(vkCreateDevice, create_device),
    ENTRY(vkDestroyDevice, drop_device),
#define PAIR(type) ENTRY(vkCreate##type, make_##type), ENTRY(vkDestroy##type, drop_##type),
    OBJECTS(PAIR)
    ENTRY(vkCreateImageView, make_view), ENTRY(vkDestroyImageView, drop_view),
    ENTRY(vkCreateRenderPass, make_pass), ENTRY(vkDestroyRenderPass, drop_pass),
    ENTRY(vkCreateGraphicsPipelines, pipelines), ENTRY(vkDestroyPipeline, drop_pipeline),
    ENTRY(vkAllocateMemory, allocate), ENTRY(vkFreeMemory, deallocate),
    ENTRY(vkCreateSwapchainKHR, make_swap), ENTRY(vkDestroySwapchainKHR, drop_swap),
    ENTRY(vkGetSwapchainImagesKHR, swap_images), ENTRY(vkAcquireNextImageKHR, acquire), ENTRY(vkQueuePresentKHR, present),
    DIRECT(vkGetDeviceQueue), DIRECT(vkDeviceWaitIdle), DIRECT(vkQueueWaitIdle), DIRECT(vkQueueSubmit),
    DIRECT(vkAllocateCommandBuffers), DIRECT(vkFreeCommandBuffers), DIRECT(vkResetCommandPool),
    DIRECT(vkBeginCommandBuffer), DIRECT(vkEndCommandBuffer), DIRECT(vkResetCommandBuffer),
    ENTRY(vkCreateDescriptorUpdateTemplateKHR, make_DescriptorUpdateTemplate),
    ENTRY(vkDestroyDescriptorUpdateTemplateKHR, drop_DescriptorUpdateTemplate),
    ENTRY(vkUpdateDescriptorSetWithTemplateKHR, vkUpdateDescriptorSetWithTemplate),
    DIRECT(vkUpdateDescriptorSetWithTemplate),
    DIRECT(vkAllocateDescriptorSets), DIRECT(vkUpdateDescriptorSets), DIRECT(vkFreeDescriptorSets),
    DIRECT(vkResetDescriptorPool), DIRECT(vkGetFenceStatus), DIRECT(vkWaitForFences), DIRECT(vkResetFences),
    DIRECT(vkGetBufferMemoryRequirements), DIRECT(vkGetImageMemoryRequirements),
    DIRECT(vkGetBufferMemoryRequirements2), DIRECT(vkGetImageMemoryRequirements2),
    ENTRY(vkGetBufferMemoryRequirements2KHR, vkGetBufferMemoryRequirements2),
    ENTRY(vkGetImageMemoryRequirements2KHR, vkGetImageMemoryRequirements2),
    DIRECT(vkBindBufferMemory), DIRECT(vkBindImageMemory), DIRECT(vkMapMemory), DIRECT(vkUnmapMemory),
    DIRECT(vkFlushMappedMemoryRanges), DIRECT(vkInvalidateMappedMemoryRanges),
    DIRECT(vkCmdPipelineBarrier), DIRECT(vkCmdClearColorImage), DIRECT(vkCmdClearDepthStencilImage),
    DIRECT(vkCmdCopyBuffer), DIRECT(vkCmdCopyBufferToImage), DIRECT(vkCmdCopyImageToBuffer),
    DIRECT(vkCmdCopyImage), DIRECT(vkCmdBlitImage), DIRECT(vkCmdFillBuffer), DIRECT(vkCmdUpdateBuffer),
    DIRECT(vkCmdBeginRenderPass), DIRECT(vkCmdEndRenderPass), DIRECT(vkCmdBindPipeline),
    DIRECT(vkCmdBindDescriptorSets), DIRECT(vkCmdSetViewport), DIRECT(vkCmdSetScissor),
    DIRECT(vkCmdBindVertexBuffers), DIRECT(vkCmdBindIndexBuffer), DIRECT(vkCmdPushConstants),
    DIRECT(vkCmdDraw), ENTRY(vkCmdDrawIndexed, draw), DIRECT(vkCmdDispatch),
};

static void *instance_proc(VkInstance instance, const char *name)
{
    if (!name) return NULL;
    void *wsi = hades_wsi_proc(name);
    if (wsi && strcmp(name, "vkCreateInstance")) return wsi;
    if (!vkGetInstanceProcAddr(instance, name)) return NULL;
    return resolve(name);
}

static void *resolve(const char *name)
{
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    for (size_t i = 0; i < sizeof commands / sizeof commands[0]; ++i) {
        if (strcmp(commands[i].im.name, name)) continue;
        pthread_mutex_lock(&lock);
        if (!commands[i].bridge) commands[i].bridge = bx_import_bridge(&commands[i].im);
        void *p = commands[i].bridge;
        pthread_mutex_unlock(&lock);
        return p;
    }
    char *label = strdup(name);
    return bx_bridge_cb(missing, label, label);
}

static void *device_proc(VkDevice device, const char *name)
{
    return name && vkGetDeviceProcAddr(device, name) ? resolve(name) : NULL;
}

void *hades_loader_proc(const char *name)
{
    return instance_proc(VK_NULL_HANDLE, name);
}
