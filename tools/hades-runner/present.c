// Developer-only round trip. Present a known color to a private ImageReader
// and verify the actual pixels. No Android activity or screen access required.
#include "shim.h"
#include "wsi.h"
#include <media/NdkImageReader.h>
#include <android/hardware_buffer.h>
#include <unistd.h>

#define CHECK(expr) do { int result = (expr); if (result) { \
    fprintf(stderr, "[hades] %s returned %d\n", #expr, result); goto done; } } while (0)
#define GUEST(name, ...) bx_call(hades_wsi_proc(#name), __VA_ARGS__)

int present_test(VkInstance instance, VkPhysicalDevice gpu)
{
    AImageReader *reader = NULL;
    AImage *image = NULL;
    ANativeWindow *window = NULL;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkSwapchainKHR swap = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    int failed = 1;
    CHECK(AImageReader_newWithUsage(1280, 720, AIMAGE_FORMAT_RGBA_8888,
                                   AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, 2, &reader));
    CHECK(AImageReader_getWindow(reader, &window));
    hades_set_window(window);
    VkBaseInStructure win = {.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    CHECK(GUEST(vkCreateWin32SurfaceKHR, 4, (u64)instance, (u64)&win, (u64)0, (u64)&surface));

    uint32_t count = 0, family;
    VkQueueFamilyProperties families[32];
    count = 32;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, families);
    for (family = 0; family < count; ++family) {
        VkBool32 supported = 0;
        CHECK(GUEST(vkGetPhysicalDeviceSurfaceSupportKHR, 4, (u64)gpu, (u64)family,
                    (u64)surface, (u64)&supported));
        if (supported && (families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) break;
    }
    if (family == count) goto done;
    const float priority = 1;
    VkDeviceQueueCreateInfo qi = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = family,
        .queueCount = 1, .pQueuePriorities = &priority
    };
    const char *ext = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo di = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &qi, .enabledExtensionCount = 1, .ppEnabledExtensionNames = &ext
    };
    CHECK(vkCreateDevice(gpu, &di, NULL, &device));
    VkQueue queue;
    vkGetDeviceQueue(device, family, 0, &queue);
    VkSurfaceCapabilitiesKHR caps;
    CHECK(GUEST(vkGetPhysicalDeviceSurfaceCapabilitiesKHR, 3, (u64)gpu, (u64)surface, (u64)&caps));
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) goto done;
    VkSwapchainCreateInfoKHR si = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = surface,
        .minImageCount = caps.minImageCount, .imageFormat = VK_FORMAT_R8G8B8A8_UNORM,
        .imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, .imageExtent = caps.currentExtent,
        .imageArrayLayers = 1, .imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .preTransform = caps.currentTransform, .compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
        .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = VK_TRUE
    };
    CHECK(vkCreateSwapchainKHR(device, &si, NULL, &swap));
    VkImage images[16];
    count = 16;
    CHECK(vkGetSwapchainImagesKHR(device, swap, &count, images));
    VkFenceCreateInfo fi = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    CHECK(vkCreateFence(device, &fi, NULL, &fence));
    uint32_t index;
    CHECK(vkAcquireNextImageKHR(device, swap, 2000000000, VK_NULL_HANDLE, fence, &index));
    CHECK(vkWaitForFences(device, 1, &fence, VK_TRUE, 2000000000));

    VkCommandPoolCreateInfo pi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = family
    };
    CHECK(vkCreateCommandPool(device, &pi, NULL, &pool));
    VkCommandBufferAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
        .commandBufferCount = 1, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY
    };
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(device, &ai, &cmd));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .image = images[index],
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &barrier);
    VkClearColorValue color = {.float32 = {1, 0, 1, 1}};
    vkCmdClearColorImage(cmd, images[index], barrier.newLayout, &color, 1, &barrier.subresourceRange);
    barrier.oldLayout = barrier.newLayout;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = 0;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                         0, 0, NULL, 0, NULL, 1, &barrier);
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd
    };
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));
    VkPresentInfoKHR present = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .swapchainCount = 1,
        .pSwapchains = &swap, .pImageIndices = &index
    };
    CHECK(vkQueuePresentKHR(queue, &present));
    for (int i = 0; i < 100 && !image; ++i) {
        media_status_t status = AImageReader_acquireNextImage(reader, &image);
        if (status == AMEDIA_IMGREADER_NO_BUFFER_AVAILABLE) usleep(10000);
        else CHECK(status);
    }
    if (!image) goto done;
    uint8_t *pixels;
    int length;
    CHECK(AImage_getPlaneData(image, 0, &pixels, &length));
    if (length < 4) goto done;
    fprintf(stderr, "[hades] %ux%u test pixel %u %u %u %u\n", si.imageExtent.width,
            si.imageExtent.height, pixels[0], pixels[1], pixels[2], pixels[3]);
    failed = pixels[0] != 255 || pixels[1] || pixels[2] != 255 || pixels[3] != 255;
done:
    if (image) AImage_delete(image);
    if (device) {
        vkDeviceWaitIdle(device);
        vkDestroyFence(device, fence, NULL);
        vkDestroyCommandPool(device, pool, NULL);
        vkDestroySwapchainKHR(device, swap, NULL);
        vkDestroyDevice(device, NULL);
    }
    if (surface) GUEST(vkDestroySurfaceKHR, 3, (u64)instance, (u64)surface, (u64)0);
    hades_set_window(NULL);
    if (reader) AImageReader_delete(reader);
    return failed;
}
