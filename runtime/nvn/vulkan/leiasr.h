// LeiaSR displays (Acer SpatialLabs, Samsung Odyssey 3D): the two eyes' pictures woven for the lenticular screen by the
// Leia SR runtime the display's own software installs. Windows: leiasr.c (Direct3D 11, a window over the game's),
// Linux: leiasr_linux.c (Vulkan, in the window's image). Called by exec.c vk_present_draw_eyes and device.c.
#pragma once
#include "vk.h"

#define LEIASR_FORMAT VK_FORMAT_B8G8R8A8_UNORM  // (encoded bytes in and out)

#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))
// (the menu) the runtime is installed here / why the 3D display gets the flat picture, "" when it doesn't
bool vk_leiasr_available(void);
const char *vk_leiasr_status(void);
bool vk_leiasr_failed(void);  // nothing will be woven until the next start: no second picture is drawn for it
// Outside a rendering: the image both eyes go into side by side, each as large as the window. NULL: no weaving now.
VkImageView vk_leiasr_eyes(VkCommandBuffer cb);
// Outside a rendering, both eyes drawn: the woven picture to draw into the window, or NULL (Windows: it goes into a
// window of its own after the present)
VkImageView vk_leiasr_weave(VkCommandBuffer cb);
// The image this frame's eyes went into, for the overlays to be drawn into both of them as well. NULL: not needed
VkImageView vk_leiasr_overlay(void);
void vk_leiasr_after_present(void);  // (every present, the mode on or off: the woven window and the lens)
#else
static inline bool vk_leiasr_available(void) { return false; }
static inline const char *vk_leiasr_status(void) { return ""; }
static inline bool vk_leiasr_failed(void) { return true; }
static inline VkImageView vk_leiasr_eyes(VkCommandBuffer cb) { (void)cb; return VK_NULL_HANDLE; }
static inline VkImageView vk_leiasr_weave(VkCommandBuffer cb) { (void)cb; return VK_NULL_HANDLE; }
static inline VkImageView vk_leiasr_overlay(void) { return VK_NULL_HANDLE; }
static inline void vk_leiasr_after_present(void) {}
#endif
