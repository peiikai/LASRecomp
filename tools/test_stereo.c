// Stereoscopic 3D's cameras (runtime/nvn/stereo.c): a block with a scene's camera gets both eyes' matrices, and what only
// looks like a camera's - a material's flags, a blur's weights, a unit matrix beside the engine's default camera - stays.
//   clang -O1 -Iruntime tools/test_stereo.c -lm -o build/test-stereo && build/test-stereo
#include <stdio.h>

#include "nvn/stereo.c"

Settings g_settings;
int stereo_mode_of(const char *key) { return !strcmp(key, "sbs") ? STEREO_SBS : STEREO_OFF; }
uint64_t plat_now_ns(void) { static uint64_t t; return t += 16666667; }
const char *stereo_mode_key(int mode) { return mode ? "sbs" : "off"; }

#define CHECK(c, ...) do { if (!(c)) { printf("FAIL " __VA_ARGS__); printf(" (line %d)\n", __LINE__); exit(1); } } while (0)
static float block[64 * 4], left[64 * 4], right[64 * 4], both[64 * 4];

static void put(int row, const float *m, int rows) { memcpy(block + row * 4, m, (size_t)rows * 16); }
// The material shaders' view, 320 bytes: the view, the projection, their product
static void camera_block(const float *view, const float *proj) {
    float v[16] = {0}, vp[16];
    memcpy(v, view, 48);
    v[15] = 1;
    mul4(vp, proj, v);
    memset(block, 0, sizeof block);
    put(0, v, 4), put(4, proj, 4), put(8, vp, 4);
}
static bool patch(uint32_t size) { return stereo_patch(block, size, size, left, right, both); }
static void frame(void) {
    static uint64_t n;
    stereo_frame_begin(++n, true);
}

int main(void) {
    g_settings.stereo_mode = STEREO_SBS;
    g_settings.stereo_depth = 3, g_settings.stereo_convergence = 22, g_settings.stereo_converge_scale = 100;
    const float proj[16] = {3.19f, 0, 0, 0, 0, 5.67f, 0, 0, 0, 0, -1.002f, -0.2002f, 0, 0, -1, 0};
    const float c = 0.6f, s = 0.8f;  // (looking down at the scene from (3, 20, 15))
    const float scene[12] = {1, 0, 0, -3, 0, c, -s, -(c * 20 - s * 15), 0, s, c, -(s * 20 + c * 15)};
    const float unit[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const uint32_t flags[4] = {128, 0, 0, 0};

    for (int i = 0; i < 2; i++) {  // (the second frame has the first one's projection to work the offset out from)
        frame();
        camera_block(scene, proj);
        CHECK(patch(320) && stereo_have_camera(), "a scene's camera isn't found");
    }
    float e = (right[3] - left[3]) / -2;
    CHECK(e > 0, "the right eye isn't to the right (%g)", (double)e);
    CHECK(fabsf(left[3] - (-3 + e)) < 1e-5f && fabsf(right[3] - (-3 - e)) < 1e-5f, "the views %g %g", (double)left[3], (double)right[3]);
    for (int k = 0; k < 2; k++) {  // each eye's product is that of its own view and projection
        const float *o = k ? right : left;
        float vp[16];
        mul4(vp, o + 16, o);
        for (int r = 0; r < 4; r++) CHECK(near_row(o + 32 + r * 4, vp + r * 4), "eye %d: the product's row %d", k, r);
    }
    CHECK(!memcmp(both, block, 16 * 4), "the shared version's view changed");

    // A material's block in the same frame: its colours, a flag that is a tiny number as a float, a unit matrix
    memset(block, 0, sizeof block);
    put(0, unit, 4), memcpy(block + 8 * 4, flags, 16), block[9 * 4] = 1.68e-6f, block[9 * 4 + 1] = 9.7e-8f;
    CHECK(!patch(144 + 32), "a material's block changed beside a scene's camera");

    // The engine's default camera: no scene, and a block like the one above stays as it is with it too
    frame();
    camera_block(unit, proj);
    CHECK(!patch(320) && !stereo_have_camera(), "the default camera is taken for a scene's");
    memset(block, 0, sizeof block);
    put(0, unit, 4), memcpy(block + 8 * 4, flags, 16), block[9 * 4] = 1.68e-6f, block[9 * 4 + 1] = 9.7e-8f;
    CHECK(!patch(144 + 32), "a material's block changed beside the default camera");
    puts("PASS: a scene's camera split for two eyes; flags, weights and unit matrices beside the default camera untouched");
    return 0;
}
