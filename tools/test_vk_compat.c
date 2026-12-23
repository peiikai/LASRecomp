// Which drivers below Vulkan 1.3 the Android backend accepts (runtime/nvn/vulkan/vk_compat.h), without a GPU.
// clang -std=gnu11 -O1 tools/test_vk_compat.c -o build/test-vk-compat && build/test-vk-compat   (needs the Vulkan headers)
#include <vulkan/vulkan_core.h>
#include "../runtime/nvn/vulkan/vk_compat.h"

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)

int main(void) {
    VkExtensionProperties all[VK_COMPAT_EXT_N + 1] = {0};
    for (size_t i = 0; i < VK_COMPAT_EXT_N; i++) snprintf(all[i].extensionName, sizeof all[i].extensionName, "%s", VK_COMPAT_EXT[i].name);
    char miss[512];
    CHECK(!vk_compat_ok(VK_API_VERSION_1_0, all, VK_COMPAT_EXT_N, miss, sizeof miss) && !miss[0]);  // (too old by itself)
    CHECK(vk_compat_ok(VK_API_VERSION_1_1, all, VK_COMPAT_EXT_N, miss, sizeof miss) && !miss[0]);
    CHECK(vk_compat_ok(VK_API_VERSION_1_2, all, VK_COMPAT_EXT_N, miss, sizeof miss) && !miss[0]);
    CHECK(vk_compat_ok(VK_API_VERSION_1_3, NULL, 0, miss, sizeof miss) && !miss[0]);  // (1.3 has it all)
    const uint32_t api[] = {VK_API_VERSION_1_1, VK_API_VERSION_1_2};
    for (int a = 0; a < 2; a++)
        for (size_t i = 0; i < VK_COMPAT_EXT_N; i++) {  // one missing: refused and named, unless that version includes it
            VkExtensionProperties e[VK_COMPAT_EXT_N];
            uint32_t n = 0;
            for (size_t j = 0; j < VK_COMPAT_EXT_N; j++) if (j != i) e[n++] = all[j];
            bool core = VK_COMPAT_EXT[i].core <= api[a];
            CHECK(vk_compat_ok(api[a], e, n, miss, sizeof miss) == core);
            CHECK(core ? !miss[0] : !strcmp(miss, VK_COMPAT_EXT[i].name));
        }
    CHECK(!vk_compat_ok(VK_API_VERSION_1_1, NULL, 0, miss, sizeof miss));  // none: every name fits in the caller's 512 bytes
    for (size_t i = 0; i < VK_COMPAT_EXT_N; i++) CHECK(strstr(miss, VK_COMPAT_EXT[i].name) != NULL);
    char small[40];
    CHECK(!vk_compat_ok(VK_API_VERSION_1_1, NULL, 0, small, sizeof small) && strlen(small) < sizeof small);
    // discard as a demote: the directives go after #version, the rest stays as it was; no discard, no change
    char *d = vk_compat_demote("#version 460\nvoid main() { discard; }\n");
    CHECK(d && !strcmp(d, "#version 460\n#extension GL_EXT_demote_to_helper_invocation : require\n#define discard demote\n"
                          "void main() { discard; }\n"));
    free(d);
    CHECK(!vk_compat_demote("#version 460\nvoid main() {}\n"));
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
