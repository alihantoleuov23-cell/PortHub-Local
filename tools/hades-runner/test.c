#include "wsi.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int window_token;
static struct ANativeWindow *window = (struct ANativeWindow *)&window_token;
static int instance_calls, surface_calls;

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties(
    const char *layer, uint32_t *count, VkExtensionProperties *props)
{
    assert(!layer);
    if (!props) { *count = 2; return VK_SUCCESS; }
    if (*count) memcpy(props[0].extensionName, "VK_KHR_android_surface", sizeof "VK_KHR_android_surface");
    if (*count < 2) return VK_INCOMPLETE;
    memcpy(props[1].extensionName, "VK_KHR_surface", sizeof "VK_KHR_surface");
    *count = 2;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo *info,
    const VkAllocationCallbacks *allocator, VkInstance *out)
{
    assert(out && !allocator && !info->pNext);
    assert(info->enabledExtensionCount == 2);
    assert(!strcmp(info->ppEnabledExtensionNames[0], "VK_KHR_android_surface"));
    assert(!strcmp(info->ppEnabledExtensionNames[1], "VK_KHR_surface"));
    instance_calls++;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateAndroidSurfaceKHR(VkInstance instance,
    const VkAndroidSurfaceCreateInfoKHR *info, const VkAllocationCallbacks *allocator, VkSurfaceKHR *out)
{
    (void)instance;
    assert(info->sType == VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR);
    assert(!info->pNext && !info->flags && info->window == window && !allocator && out);
    surface_calls++;
    return VK_ERROR_NATIVE_WINDOW_IN_USE_KHR;
}

int main(void)
{
    uint32_t count = 0;
    VkExtensionProperties props[2] = {0};
    assert(hades_extensions(NULL, &count, NULL) == VK_SUCCESS && count == 2);
    count = 1;
    assert(hades_extensions(NULL, &count, props) == VK_INCOMPLETE);
    assert(!strcmp(props[0].extensionName, "VK_KHR_win32_surface") && !props[1].extensionName[0]);
    count = 2;
    assert(hades_extensions(NULL, &count, props) == VK_SUCCESS);
    const char *names[] = {props[0].extensionName, props[1].extensionName};
    VkInstanceCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .enabledExtensionCount = 2, .ppEnabledExtensionNames = names,
    };
    VkInstance instance = VK_NULL_HANDLE;
    VkAllocationCallbacks guest = {0};
    assert(hades_instance(&ci, &guest, &instance) == VK_SUCCESS);
    assert(ci.ppEnabledExtensionNames == names && !strcmp(names[0], "VK_KHR_win32_surface"));
    ci.pNext = &guest;
    assert(hades_instance(&ci, &guest, &instance) == VK_ERROR_FEATURE_NOT_PRESENT);
    VkBaseInStructure win = {.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    VkSurfaceKHR surface;
    assert(hades_surface(NULL, instance, &win, &surface) == VK_ERROR_SURFACE_LOST_KHR);
    assert(hades_surface(window, instance, &win, &surface) == VK_ERROR_NATIVE_WINDOW_IN_USE_KHR);
    win.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
    assert(hades_surface(window, instance, &win, &surface) == VK_ERROR_INITIALIZATION_FAILED);
    assert(instance_calls == 1 && surface_calls == 1);
    puts("Hades Vulkan WSI tests passed");
    return 0;
}
