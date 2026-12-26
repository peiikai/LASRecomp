// The discards of the shaders compiled below Vulkan 1.3 on Android (runtime/nvn/vulkan/vk_compat.h), without a GPU.
// clang -std=gnu11 -O1 tools/test_vk_compat.c -o build/test-vk-compat && build/test-vk-compat
#include <stdio.h>
#include "../runtime/nvn/vulkan/vk_compat.h"

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)

int main(void) {
    // discard as a demote: the directives go after #version, the rest stays as it was; no discard, no change
    char *d = vk_compat_demote("#version 460\nvoid main() { discard; }\n");
    CHECK(d && !strcmp(d, "#version 460\n#extension GL_EXT_demote_to_helper_invocation : require\n#define discard demote\n"
                          "void main() { discard; }\n"));
    free(d);
    CHECK(!vk_compat_demote("#version 460\nvoid main() {}\n"));
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
