// Stereoscopic 3D's cameras (runtime/nvn/stereo.c): a block with a scene's camera gets both eyes' matrices, and what only
// looks like a camera's - a material's flags, a blur's weights, a unit matrix beside the engine's default camera - stays.
// Then the automatic screen plane: which depth buffer it goes by, and how it keeps up with a camera that moves in.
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
static uint64_t frames;
static void frame(void) { stereo_frame_begin(++frames, true); }

// A frame seen from height y over ground at height g, looking down as steeply as in main's scene. The depth of two frames
// ago arrives in it. Returns the plane's distance over the ground's
static float shot(float y, float g, const float *proj) {
    static float dist[3];
    const float c = 0.6f, s = 0.8f, v[12] = {1, 0, 0, 0, 0, c, -s, -c * y, 0, s, c, -s * y};
    float d[96], pc, e;
    frame();
    stereo_status(&pc, &e);
    camera_block(v, proj);
    CHECK(patch(320), "a scene's camera isn't found");
    memmove(dist, dist + 1, sizeof dist - sizeof dist[0]), dist[2] = (y - g) / s;
    for (int i = 0; i < 96; i++) d[i] = dist[0];
    if (dist[0] > 0) stereo_depth_note(d, 96, frames - 2);
    return pc / dist[1];  // (what the frame before saw is the last the plane can know of)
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

    // The scene's depth buffer among those of a frame, in the order they come: a shadow map with an effect in it, the scene,
    // a dungeon's darkness, a small copy for the depth of field
    StereoDepths d = {0};
    int shadow, picture, dark, small;
    CHECK(!stereo_depth_scene(&d), "a depth buffer in a frame without one");
    for (int i = 0; i < 300; i++) stereo_depth_draw(&d, &shadow, 2048, 2048);
    CHECK(!stereo_depth_scene(&d), "the shadow map is taken for the scene's depth");
    for (int i = 0; i < 100; i++) stereo_depth_draw(&d, &picture, 1920, 1080);
    for (int i = 0; i < 3; i++) stereo_depth_draw(&d, &dark, 1920, 1080);
    for (int i = 0; i < 200; i++) stereo_depth_draw(&d, &small, 480, 270);
    CHECK(stereo_depth_scene(&d) == &picture, "not the scene's depth");
    stereo_depth_forget(&d, &picture);
    CHECK(stereo_depth_scene(&d) == &dark, "a depth buffer that is gone");

    // The camera moves in from 23 to 16.5 away within 24 frames, as for a text box: the plane goes with it. Then up a stair
    // with Link: the ground is as far away as before, and the plane stays
    g_settings.stereo_auto_converge = true;
    float y = 0, off = 0, worst = 0;
    for (int i = 0; i < 40; i++) off = shot(y = 23 * 0.8f, 0, proj);
    CHECK(fabsf(off - 1) < 0.01f, "the plane isn't at the ground: %.3f", (double)off);
    for (int i = 1; i <= 40; i++) {
        float t = i < 24 ? (float)i / 24 : 1;
        off = shot(y = (23 - 6.5f * t * t * (3 - 2 * t)) * 0.8f, 0, proj);
        worst = fmaxf(worst, fabsf(off - 1));
    }
    CHECK(worst < 0.06f, "the plane is %.0f%% behind the camera", 100 * (double)worst);
    for (int i = 0; i < 60; i++) shot(y, 0, proj);
    worst = 0;
    for (int i = 1; i <= 60; i++) {
        float up = i < 40 ? 1.5f * (float)i / 40 : 1.5f;
        worst = fmaxf(worst, fabsf(shot(y + up, up, proj) - 1));
    }
    CHECK(worst < 0.01f, "the plane moves by %.1f%% on a stair", 100 * (double)worst);
    puts("PASS: the scene's depth buffer found; the screen plane goes with a camera that moves in and stays put on a stair");
    puts("PASS: a scene's camera split for two eyes; flags, weights and unit matrices beside the default camera untouched");
    return 0;
}
