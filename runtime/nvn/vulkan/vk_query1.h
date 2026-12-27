// Vulkan 1.0 drivers (Android): the backend's four queries of 1.1, vkGetPhysicalDeviceFeatures2, Properties2,
// MemoryProperties2 and FormatProperties2. query1_install puts VK_KHR_get_physical_device_properties2's functions in
// their place, or without that extension 1.0's own queries: the structures chained to one then stay as the caller made
// them (zeros: nothing supported). tools/test_vk_query1.c checks them without a GPU.
// After ES-Six's Vulkan 1.0 support in mamcjr's LASRecompAndroid (MIT).
#pragma once
#include <stdbool.h>

static VKAPI_ATTR void VKAPI_CALL query1_features(VkPhysicalDevice pd, VkPhysicalDeviceFeatures2 *f) {
    vkGetPhysicalDeviceFeatures(pd, &f->features);
}
static VKAPI_ATTR void VKAPI_CALL query1_properties(VkPhysicalDevice pd, VkPhysicalDeviceProperties2 *p) {
    vkGetPhysicalDeviceProperties(pd, &p->properties);
}
static VKAPI_ATTR void VKAPI_CALL query1_memory(VkPhysicalDevice pd, VkPhysicalDeviceMemoryProperties2 *m) {
    vkGetPhysicalDeviceMemoryProperties(pd, &m->memoryProperties);
}
static VKAPI_ATTR void VKAPI_CALL query1_format(VkPhysicalDevice pd, VkFormat f, VkFormatProperties2 *p) {
    vkGetPhysicalDeviceFormatProperties(pd, f, &p->formatProperties);
}

// After volkLoadInstance; ext: the instance has VK_KHR_get_physical_device_properties2 enabled
static void query1_install(bool ext) {
    vkGetPhysicalDeviceFeatures2 = ext ? vkGetPhysicalDeviceFeatures2KHR : query1_features;
    vkGetPhysicalDeviceProperties2 = ext ? vkGetPhysicalDeviceProperties2KHR : query1_properties;
    vkGetPhysicalDeviceMemoryProperties2 = ext ? vkGetPhysicalDeviceMemoryProperties2KHR : query1_memory;
    vkGetPhysicalDeviceFormatProperties2 = ext ? vkGetPhysicalDeviceFormatProperties2KHR : query1_format;
}
