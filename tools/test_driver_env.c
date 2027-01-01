// The Driver variables setting's text (runtime/nvn/vulkan/driver_env.h), without a GPU: which pairs reach the driver.
// clang -std=gnu11 -O1 tools/test_driver_env.c -o build/test-driver-env && build/test-driver-env
#include <stdio.h>
#include "../runtime/nvn/vulkan/driver_env.h"

static int checks, failed;
static void check(const char *text, const char *want) {  // want: "[NAME|value]" for each pair
    char buf[256], got[512] = "", *p = buf, *name, *value;
    snprintf(buf, sizeof buf, "%s", text);
    while (driver_env_next(&p, &name, &value)) {
        size_t n = strlen(got);
        snprintf(got + n, sizeof got - n, "[%s|%s]", name, value);
    }
    checks++;
    if (strcmp(got, want)) failed++, printf("FAILED \"%s\": %s, not %s\n", text, got, want);
}

int main(void) {
    check("", "");
    check("  ; ,\t", "");
    check("TU_DEBUG=nolrz", "[TU_DEBUG|nolrz]");
    check("TU_DEBUG=nolrz FD_DEV_FEATURES=enable_tp_ubwc_flag_hint=1", "[TU_DEBUG|nolrz][FD_DEV_FEATURES|enable_tp_ubwc_flag_hint=1]");
    check(" TU_DEBUG=nolrz;\tA_1=2 ", "[TU_DEBUG|nolrz][A_1|2]");
    check("TU_DEBUG=nolrz,noubwc", "[TU_DEBUG|nolrz,noubwc]");          // (a value's own commas)
    check("TU_DEBUG=nolrz,noubwc,FD_X=1", "[TU_DEBUG|nolrz,noubwc][FD_X|1]");
    check("TU_DEBUG=nolrz, FD_X=1", "[TU_DEBUG|nolrz,][FD_X|1]");
    check("TU_DEBUG=", "[TU_DEBUG|]");
    check("export TU_DEBUG=sysmem", "[TU_DEBUG|sysmem]");                 // (no pair: skipped)
    check("nolrz =x 1A=2 A-B=3 A=4", "[A|4]");                            // (no names of variables)
    check("LARECOMP_VK_DRIVER=/x LD_PRELOAD=/y MESA_DEBUG=1", "[MESA_DEBUG|1]");
    check("LD_PRELOAD=/y", "");
    check("LDX=1 LARECOMP=2", "[LDX|1][LARECOMP|2]");
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
