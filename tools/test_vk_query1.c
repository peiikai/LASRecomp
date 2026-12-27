// The queries of a Vulkan 1.0 driver (runtime/nvn/vulkan/vk_query1.h), without a GPU.
// clang -std=gnu11 -O1 tools/test_vk_query1.c -o build/test-vk-query1 && build/test-vk-query1   (needs the Vulkan headers)
#define VK_NO_PROTOTYPES
#include <stdint.h>
#include <stdio.h>
#include <vulkan/vulkan_core.h>

static VkPhysicalDevice asked;
static int khr;
static void vkGetPhysicalDeviceFeatures(VkPhysicalDevice pd, VkPhysicalDeviceFeatures *f) { asked = pd, f->shaderInt64 = VK_TRUE; }
static void vkGetPhysicalDeviceProperties(VkPhysicalDevice pd, VkPhysicalDeviceProperties *p) { asked = pd, p->vendorID = 0x5143; }
static void vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice pd, VkPhysicalDeviceMemoryProperties *m) { asked = pd, m->memoryHeapCount = 3; }
static void vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice pd, VkFormat f, VkFormatProperties *p) {
    asked = pd, p->optimalTilingFeatures = (VkFormatFeatureFlags)f;
}
static VKAPI_ATTR void VKAPI_CALL khr_features(VkPhysicalDevice pd, VkPhysicalDeviceFeatures2 *f) { (void)pd, (void)f, khr |= 1; }
static VKAPI_ATTR void VKAPI_CALL khr_properties(VkPhysicalDevice pd, VkPhysicalDeviceProperties2 *p) { (void)pd, (void)p, khr |= 2; }
static VKAPI_ATTR void VKAPI_CALL khr_memory(VkPhysicalDevice pd, VkPhysicalDeviceMemoryProperties2 *m) { (void)pd, (void)m, khr |= 4; }
static VKAPI_ATTR void VKAPI_CALL khr_format(VkPhysicalDevice pd, VkFormat f, VkFormatProperties2 *p) { (void)pd, (void)f, (void)p, khr |= 8; }
static PFN_vkGetPhysicalDeviceFeatures2 vkGetPhysicalDeviceFeatures2, vkGetPhysicalDeviceFeatures2KHR = khr_features;
static PFN_vkGetPhysicalDeviceProperties2 vkGetPhysicalDeviceProperties2, vkGetPhysicalDeviceProperties2KHR = khr_properties;
static PFN_vkGetPhysicalDeviceMemoryProperties2 vkGetPhysicalDeviceMemoryProperties2, vkGetPhysicalDeviceMemoryProperties2KHR = khr_memory;
static PFN_vkGetPhysicalDeviceFormatProperties2 vkGetPhysicalDeviceFormatProperties2, vkGetPhysicalDeviceFormatProperties2KHR = khr_format;
#include "../runtime/nvn/vulkan/vk_query1.h"

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)

int main(void) {
    VkPhysicalDevice pd = (VkPhysicalDevice)(uintptr_t)7;
    VkPhysicalDeviceVulkan12Features f12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceFeatures2 f = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f12};
    VkPhysicalDeviceProperties2 p = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    VkPhysicalDeviceMemoryProperties2 m = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
    VkFormatProperties2 fp = {.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2};
    // without the extension: 1.0's queries, and nothing in the chained structure
    query1_install(false);
    vkGetPhysicalDeviceFeatures2(pd, &f);
    CHECK(asked == pd && f.features.shaderInt64 && f.pNext == &f12 && !f12.timelineSemaphore && !f12.bufferDeviceAddress);
    vkGetPhysicalDeviceProperties2(pd, &p);
    CHECK(p.properties.vendorID == 0x5143);
    vkGetPhysicalDeviceMemoryProperties2(pd, &m);
    CHECK(m.memoryProperties.memoryHeapCount == 3);
    vkGetPhysicalDeviceFormatProperties2(pd, VK_FORMAT_D16_UNORM, &fp);
    CHECK(fp.formatProperties.optimalTilingFeatures == (VkFormatFeatureFlags)VK_FORMAT_D16_UNORM && !khr);
    // with it: its functions
    query1_install(true);
    vkGetPhysicalDeviceFeatures2(pd, &f);
    vkGetPhysicalDeviceProperties2(pd, &p);
    vkGetPhysicalDeviceMemoryProperties2(pd, &m);
    vkGetPhysicalDeviceFormatProperties2(pd, VK_FORMAT_D16_UNORM, &fp);
    CHECK(khr == 15);
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
