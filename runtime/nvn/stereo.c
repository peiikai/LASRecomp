// Stereoscopic 3D: the scene from two cameras, one per eye.
//
// The game draws one picture a frame. For 3D the renderer draws the frame's commands twice (vulkan/record.c's tape), the
// second time with the other eye's camera. The cameras are made here: the game's uniform blocks are read as they are
// copied for a draw, the camera matrices in them are recognized by what they are (a perspective projection, a rigid view
// and their product), and each eye's copy of the block gets that eye's matrices in the same places. Nothing in the game's
// memory changes, so its own work - culling, animation, sound, saves - never sees a second camera.
//
// An eye is the game's camera moved by e along its own right axis, with an off-axis projection: the two views meet at
// the screen plane, a distance C in front of the camera, and what lies there has no parallax. The further away
// something is, the further apart its two pictures, up to `depth` (a share of the picture's width) at infinity:
//     view'[0][3] = view[0][3] -+ e        proj'[0][2] = proj[0][2] -+ P00 e / C        e = depth C / P00
// The offset is in the projection rather than turning the cameras inwards (toe-in bends the picture apart vertically) or
// shearing the view matrix (shaders take the view for a rotation and turn it round by transposing it).
//
// Only perspective projections as wide as a picture are cameras here: the light's views (orthographic), the maps drawn
// from above and the square views of an environment map or a spot light belong to both eyes and stay as they are.
//
//   LARECOMP_STEREO=<mode>       override the setting (off, sbs, ou, leiasr)
//   LARECOMP_STEREO_EYE=<d>      each eye's offset in the game's units instead of the depth setting's (0: two equal pictures)
//   LARECOMP_STEREO_PLANE=<d>    the screen plane's distance instead of the setting's or the automatic one
//   LARECOMP_LOG_STEREO=1        the cameras found, the screen plane and what is drawn twice, every 300 frames; blocks
//                                with a perspective matrix that no known camera explains, once each. 2: also what the
//                                automatic convergence sees and does, every 15 frames and at every cut
#include "stereo.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "../platform.h"
#include "../rt.h"
#include "../settings.h"

static int log_on(void) {
    static int on = -1;
    if (on < 0) on = getenv("LARECOMP_LOG_STEREO") ? atoi(getenv("LARECOMP_LOG_STEREO")) : 0;
    return on;
}
static float env_float(const char *name, float none) {
    const char *e = getenv(name);
    return e && *e ? (float)atof(e) : none;
}

int stereo_mode_wanted(void) {
    static int env = -2;
    if (env == -2) {
        const char *e = getenv("LARECOMP_STEREO");
        env = e && *e ? stereo_mode_of(e) : -1;
    }
    int m = env >= 0 ? env : g_settings.stereo_mode;
    return m > STEREO_OFF && m < STEREO_COUNT ? m : STEREO_OFF;
}

// ================================================================== the cameras of the frame
// Matrices as the game stores them: rows of four floats, vectors on the right (clip = proj view world).
enum { M_VIEW, M_PROJ, M_VIEW_PROJ, M_INV_VIEW, M_INV_PROJ, M_INV_VIEW_PROJ, M_COUNT };
static const uint8_t M_ROWS[M_COUNT] = {3, 4, 4, 3, 4, 4};  // (views are often stored without their last row)
typedef struct {
    float m[M_COUNT][16];         // as the game has them
    float eye[2][M_COUNT][16];    // the left and the right eye's
    float first[M_COUNT], tol[M_COUNT];  // each matrix's first number and how close another working-out comes to it
    float pos[3], eye_pos[2][3];
    uint32_t uses;                // blocks patched with it this frame
} Cam;
#define CAMS 6
static Cam cams[CAMS];
static int ncams;
static int frame_on;  // the frame's 3D mode (STEREO_*, 0: a flat frame)
static uint64_t frame_no;
static float eye_e, plane_c = 10.0f;  // the offset of each eye, the screen plane's distance
static float both_shift;  // (stereo_patch's `both`) how far the eyes see beyond the game's camera, for a projection of 1
static float main_p00 = 0;  // the main camera of the last frame (cam_main): its projection, ...
static float main_pos[3], main_dir[3];
static bool main_known;

static void mul4(float *o, const float *a, const float *b) {
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            o[r * 4 + c] = a[r * 4] * b[c] + a[r * 4 + 1] * b[4 + c] + a[r * 4 + 2] * b[8 + c] + a[r * 4 + 3] * b[12 + c];
}
static bool near_row_by(const float *a, const float *b, float tol) {  // the same row, computed another way
    float mx = 1.0f;
    for (int i = 0; i < 4; i++) { float m = fabsf(b[i]); if (m > mx) mx = m; }
    for (int i = 0; i < 4; i++) if (!(fabsf(a[i] - b[i]) <= tol * mx)) return false;
    return true;
}
static bool near_row(const float *a, const float *b) { return near_row_by(a, b, 2e-5f); }
// (the inverse of the product is what the engine inverts in single precision: with the near plane at 0.1 and the far one
// at 100 its numbers are some 5e-5 off. All four rows have to be this close, which no other matrix of a frame is)
static const float M_TOL[M_COUNT] = {2e-5f, 2e-5f, 2e-5f, 2e-5f, 2e-5f, 3e-4f};

// A perspective projection of a picture: (x 0 sx 0) (0 y sy 0) (0 0 a b) (0 0 -1 0), wider than high
static bool is_projection(const float *p) {
    if (p[12] != 0 || p[13] != 0 || p[14] != -1 || p[15] != 0) return false;
    if (p[1] != 0 || p[3] != 0 || p[4] != 0 || p[7] != 0 || p[8] != 0 || p[9] != 0) return false;
    float x = fabsf(p[0]), y = fabsf(p[5]);
    return x > 0.02f && x < 60.0f && y > 0.02f && y < 60.0f && fabsf(p[2]) < 4 && fabsf(p[6]) < 4 && p[11] != 0 && y > 1.2f * x;
}
static bool is_view(const float *v) {  // three rows, a rotation and a translation
    for (int i = 0; i < 3; i++)
        for (int j = i; j < 3; j++) {
            float d = v[i * 4] * v[j * 4] + v[i * 4 + 1] * v[j * 4 + 1] + v[i * 4 + 2] * v[j * 4 + 2];
            if (!(fabsf(d - (i == j ? 1.0f : 0.0f)) < 1e-3f)) return false;
        }
    return isfinite(v[3]) && isfinite(v[7]) && isfinite(v[11]);
}

static void inverses(const float *v, const float *p, float *iv, float *ip, float *ivp) {
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) iv[r * 4 + c] = v[c * 4 + r];
        iv[r * 4 + 3] = -(v[r] * v[3] + v[4 + r] * v[7] + v[8 + r] * v[11]);
    }
    iv[12] = iv[13] = iv[14] = 0, iv[15] = 1;
    memset(ip, 0, 64);
    ip[0] = 1 / p[0], ip[3] = p[2] / p[0];
    ip[5] = 1 / p[5], ip[7] = p[6] / p[5];
    ip[11] = -1;
    ip[14] = 1 / p[11], ip[15] = p[10] / p[11];
    mul4(ivp, iv, ip);
}

// The camera with this view (three rows) and projection: found, or added. NULL: no room.
static Cam *cam_of(const float *v, const float *p) {
    for (int i = 0; i < ncams; i++) {
        const Cam *k = &cams[i];
        bool same = true;
        for (int r = 0; r < 3 && same; r++) same = near_row(v + r * 4, k->m[M_VIEW] + r * 4);
        for (int r = 0; r < 3 && same; r++) same = near_row(p + r * 4, k->m[M_PROJ] + r * 4);
        if (same) return &cams[i];
    }
    if (ncams == CAMS) return NULL;
    Cam *k = &cams[ncams++];
    memset(k, 0, sizeof *k);
    float *kv = k->m[M_VIEW], *kp = k->m[M_PROJ];
    memcpy(kv, v, 48);
    kv[15] = 1;
    memcpy(kp, p, 64);
    mul4(k->m[M_VIEW_PROJ], kp, kv);
    inverses(kv, kp, k->m[M_INV_VIEW], k->m[M_INV_PROJ], k->m[M_INV_VIEW_PROJ]);
    for (int i = 0; i < 3; i++) k->pos[i] = k->m[M_INV_VIEW][i * 4 + 3];
    for (int i = 0; i < M_COUNT; i++) {  // (near_row's tolerance)
        k->first[i] = k->m[i][0], k->tol[i] = 1.0f;
        for (int j = 0; j < 4; j++) k->tol[i] = fmaxf(k->tol[i], fabsf(k->m[i][j]));
        k->tol[i] *= M_TOL[i];
    }
    for (int s = 0; s < 2; s++) {
        float d = s ? eye_e : -eye_e;  // (the right eye to the right)
        float *ev = k->eye[s][M_VIEW], *ep = k->eye[s][M_PROJ];
        memcpy(ev, kv, 64);
        memcpy(ep, kp, 64);
        ev[3] -= d;
        ep[2] -= kp[0] * d / plane_c;
        mul4(k->eye[s][M_VIEW_PROJ], ep, ev);
        inverses(ev, ep, k->eye[s][M_INV_VIEW], k->eye[s][M_INV_PROJ], k->eye[s][M_INV_VIEW_PROJ]);
        for (int i = 0; i < 3; i++) k->eye_pos[s][i] = k->eye[s][M_INV_VIEW][i * 4 + 3];
    }
    if (log_on()) {
        static int n;
        if (n++ < 60)
            LOG("[stereo] frame %llu camera %d: at %.2f %.2f %.2f, projection %.4f %.4f (depth terms %.5f %.5f)\n",
                (unsigned long long)frame_no, ncams - 1, k->pos[0], k->pos[1], k->pos[2], p[0], p[5], p[10], p[11]);
    }
    return k;
}

// The layouts the engine keeps a camera in (rows of the block): a view and a projection to take the camera from. The
// rest of a block - and every other block - is then searched for that camera's matrices.
static const struct { uint32_t size, view, proj, view_proj; } LAYOUTS[] = {
    {1024, 9, 23, 0},  // the environment's view constants (the engine's own passes)
    {320, 0, 4, 8},    // the material shaders' view
    {256, 0, 4, 8},    // ... its shorter form
};
// The engine's camera when a frame has no scene (the title's picture, the name screen behind it): at the origin, not turned.
// Nothing is seen through it, and it can't be told apart: every row of zeros or small integers (a material's flags, a
// blur's last weights) would be its position, every unit matrix its view. The name screen's OK button lost its round ends.
static bool is_default_view(const float *v) {
    for (int i = 0; i < 12; i++) if (fabsf(v[i] - (i % 5 == 0)) > 1e-6f) return false;
    return true;
}
static void cam_find(const float *f, uint32_t whole) {
    for (size_t i = 0; i < sizeof LAYOUTS / sizeof LAYOUTS[0]; i++) {
        if (whole != LAYOUTS[i].size) continue;
        const float *p = f + LAYOUTS[i].proj * 4, *v = f + LAYOUTS[i].view * 4;
        if (!is_projection(p) || !is_view(v) || is_default_view(v)) continue;
        float t[16], u[16];
        memcpy(t, v, 48);
        t[12] = t[13] = t[14] = 0, t[15] = 1;
        mul4(u, p, t);
        bool same = true;
        for (int r = 0; r < 4 && same; r++) same = near_row(f + (LAYOUTS[i].view_proj + r) * 4, u + r * 4);
        if (!same) continue;
        cam_of(v, p);
        return;
    }
}

// (the log) a perspective matrix in a block that no camera's matrices explain: a view this module doesn't know yet
static void log_unknown(const float *f, uint32_t rows, uint32_t whole) {
    for (uint32_t r = 0; r + 4 <= rows; r++) {
        if (!is_projection(f + r * 4)) continue;
        static uint64_t seen[64];
        static int n;
        uint64_t key = (uint64_t)whole << 32 | r;
        for (int i = 0; i < n; i++) if (seen[i] == key) return;
        if (n == 64) return;
        seen[n++] = key;
        const float *p = f + r * 4;
        LOG("[stereo] frame %llu: a projection at row %u of a %u-byte block belongs to no camera (%.4f %.4f %.4f %.4f)\n",
            (unsigned long long)frame_no, r, whole, p[0], p[5], p[10], p[11]);
        for (uint32_t i = 0; i < rows && i < 24; i++) LOG("[stereo]   row %2u: %12.5f %12.5f %12.5f %12.5f\n", i, f[i * 4], f[i * 4 + 1], f[i * 4 + 2], f[i * 4 + 3]);
        for (int i = 0; i < ncams; i++) LOG("[stereo]   camera %d: at %.3f %.3f %.3f, projection %.4f %.4f\n", i, cams[i].pos[0], cams[i].pos[1], cams[i].pos[2], cams[i].m[M_PROJ][0], cams[i].m[M_PROJ][5]);
        return;
    }
}

bool stereo_patch(const void *src, uint32_t size, uint32_t whole, void *left, void *right, void *both) {
    if (!frame_on || size < 48 || size > 0x2000 || whole > 0x2000) return false;
    const float *f = src;
    if (whole < size) whole = size;
    cam_find(f, whole);
    float *out[2] = {left, right};
    bool hit = false;
    uint32_t rows = size / 16;
    for (uint32_t r = 0; r < rows; r++) {
        const float *q = f + r * 4;
        for (int c = 0; c < ncams; c++) {
            Cam *k = &cams[c];
            int found = -1;
            for (int m = 0; m < M_COUNT && found < 0; m++) {
                // (as much of the matrix as the shader reads: at the end of the block it may be cut off)
                // (nearly every row fails on its first number: a frame has some 30000 rows)
                if (!(fabsf(q[0] - k->first[m]) <= k->tol[m])) continue;
                uint32_t n = M_ROWS[m], have = rows - r < n ? rows - r : n;
                if (have < 2 || !near_row_by(q, k->m[m], M_TOL[m])) continue;
                bool same = true;
                for (uint32_t i = 1; i < have && same; i++) same = near_row_by(q + i * 4, k->m[m] + i * 4, M_TOL[m]);
                if (same) found = m;
            }
            bool at = found < 0 && (q[0] != 0 || q[2] != 0);  // its position (worked out from the inverse another way)
            for (int i = 0; i < 3 && at; i++) at = fabsf(q[i] - k->pos[i]) <= 2e-6f * fmaxf(1.0f, fabsf(k->pos[i]));
            if (found < 0 && !at) continue;
            if (!hit) {
                memcpy(left, src, size);
                memcpy(right, src, size);
                memcpy(both, src, size);
                hit = true;
            }
            for (int s = 0; s < 2; s++) {
                if (at) { memcpy(out[s] + r * 4, k->eye_pos[s], 12); continue; }
                for (uint32_t i = 0; i < M_ROWS[found] && r + i < rows; i++) memcpy(out[s] + (r + i) * 4, k->eye[s][found] + i * 4, 16);
            }
            if (found == M_PROJ) ((float *)both)[r * 4 + 2] = fabsf(k->m[M_PROJ][0]) * both_shift;
            k->uses++;
            if (found >= 0) r += M_ROWS[found] - 1;
            break;
        }
    }
    if (log_on() && !hit) log_unknown(f, whole / 16, whole);
    return hit;
}

// The frame's main camera, so far: the one the most blocks were patched with. NULL: none
static const Cam *cam_main(void) {
    int best = -1;
    for (int i = 0; i < ncams; i++) if (best < 0 || cams[i].uses > cams[best].uses) best = i;
    return best < 0 ? NULL : &cams[best];
}

int stereo_on(void) { return frame_on; }
bool stereo_have_camera(void) { return frame_on && ncams > 0; }

// ================================================================== the screen plane
// Automatic: the plane goes where the picture's subject is, from the scene's own depth (a grid of samples over the
// middle of the picture, a frame or two old: stereo_depth_note), so that what the camera looks at has no parallax,
// what is nearer comes a little out of the screen and the rest lies behind it. It eases there while the camera moves,
// and jumps at a cut: a plane still on its way from the last shot would show the new one doubled. A camera that moves in
// on someone who talks, or back out, takes the plane along (plane_follow): easing alone was a second behind it.
// Manual: the setting's distance.
//
// Which depth buffer is the scene's: a frame has several with a camera's draws. The largest, and of those as large the one
// with the most draws - not the last: a dungeon's or a castle's darkness comes after the scene, with an empty one, and the
// plane stayed where it was at the door. And never one that isn't a picture's shape: the shadow map is square, larger than
// the scene, and gets draws with a camera's block while an effect is there (an enemy's puff, a pot's pieces, cut grass).
// Its depths, taken for the scene's, put the plane right in front of the camera.
void stereo_depth_draw(StereoDepths *d, void *image, uint32_t w, uint32_t h) {
    if (w * 5 < h * 6) return;  // (as is_projection)
    for (int i = 0; i < d->n; i++) if (d->of[i].image == image) { d->of[i].draws++; return; }
    if (d->n == (int)(sizeof d->of / sizeof d->of[0])) return;
    d->of[d->n].image = image, d->of[d->n].w = w, d->of[d->n].h = h, d->of[d->n].draws = 1;
    d->n++;
}
void stereo_depth_forget(StereoDepths *d, const void *image) {
    for (int i = 0; i < d->n; i++) if (d->of[i].image == image) d->of[i--] = d->of[--d->n];
}
void *stereo_depth_scene(const StereoDepths *d) {
    int k = -1;
    for (int i = 0; i < d->n; i++) {
        uint64_t a = (uint64_t)d->of[i].w * d->of[i].h, b = k < 0 ? 0 : (uint64_t)d->of[k].w * d->of[k].h;
        if (a > b || (a == b && d->of[i].draws > d->of[k].draws)) k = i;
    }
    return k < 0 ? NULL : d->of[k].image;
}

static float seen[96];
static int nseen;
static uint64_t seen_frame;
void stereo_depth_note(const float *dist, int n, uint64_t frame) {
    if (n > (int)(sizeof seen / sizeof seen[0])) n = (int)(sizeof seen / sizeof seen[0]);
    memcpy(seen, dist, sizeof *dist * (size_t)n);
    nseen = n;
    seen_frame = frame;
}
bool stereo_depth_terms(float *a, float *b) {
    const Cam *k = cam_main();
    if (!k) return false;
    *a = k->m[M_PROJ][10], *b = k->m[M_PROJ][11];
    return true;
}
void stereo_status(float *convergence, float *eye) { *convergence = plane_c, *eye = eye_e; }

// The camera of the last frames: its height, and how far down it looks (the sine). The depth comes a frame or two late, and
// belongs to the camera of its own frame.
static struct { uint64_t frame; float y, down; } shots[16];
// A new depth (`target`: the plane it asks for) and the one before it. Between the two the camera may have moved in or out:
// the plane keeps its height in the world, as the ground and who stands on it do, and so its distance changes at once by as
// much as the camera's did. By no more than the target did, though, and not the other way: up a stair the camera rises with
// Link, and what it looks at stays as far away. Returns the change (0: none; a camera that looks along the ground).
static float plane_follow(float target, float scale, bool cut) {
    static uint64_t last;
    static float last_target, last_y, last_down;
    if (seen_frame == last) return 0;
    int i = (int)(seen_frame % (sizeof shots / sizeof shots[0]));
    float y = shots[i].y, down = shots[i].frame == seen_frame ? shots[i].down : 0, move = 0;
    if (!cut && down > 0.25f && last_down > 0.25f) {
        float c = plane_c / scale, by = scale * ((y - (last_y - last_down * c)) / down - c), want = target - last_target;
        if (by * want > 0) move = fabsf(by) < fabsf(want) ? by : want;
    }
    last = seen_frame, last_target = target, last_y = y, last_down = down;
    return move;
}

static void plane_update(void) {
    static uint64_t last_ns;
    static float last_pos[3], last_dir[3], last_p00;
    static bool have, resting;
    static int settle;
    static float fixed = -1;
    if (fixed < 0) fixed = fmaxf(env_float("LARECOMP_STEREO_PLANE", 0), 0);
    if (fixed > 0 || !g_settings.stereo_auto_converge) {
        plane_c = fixed > 0 ? fixed : fminf(fmaxf(g_settings.stereo_convergence, 1.0f), 200.0f);
        have = false;
        return;
    }
    if (!main_known) return;
    uint64_t now = plat_now_ns();
    float dt = have && now > last_ns ? (float)(now - last_ns) / 1e9f : 0.0f;
    if (dt > 0.1f) dt = 0.1f;
    // A cut: the camera somewhere else, looking another way or through another lens from one frame to the next
    float travel = 0, turn = 0;
    for (int i = 0; i < 3; i++) {
        float d = main_pos[i] - last_pos[i];
        travel += d * d;
        turn += main_dir[i] * last_dir[i];
    }
    bool cut = !have || travel > 0.0625f * plane_c * plane_c || turn < 0.94f || fabsf(main_p00 - last_p00) > 0.2f * last_p00;
    memcpy(last_pos, main_pos, sizeof last_pos);
    memcpy(last_dir, main_dir, sizeof last_dir);
    last_p00 = main_p00;
    last_ns = now;
    if (cut) settle = 8;  // (the new shot's depth arrives a few frames later: it is taken at once as well)
    if (nseen < 8 || seen_frame + 30 < frame_no) return;  // (nothing seen lately: the plane stays)
    // The nearer third of what the middle of the picture shows: most of it behind the screen, the nearest a little out
    // - but the nearest things in the middle, where the characters are, come out by at most a third of the depth: what
    // lies further in front of the screen is hard to look at, and is where a 3D display's ghosting shows most
    float subject = fminf(seen[nseen / 3], 1.33f * seen[nseen / 24]);
    float scale = fminf(fmaxf((float)g_settings.stereo_converge_scale, 50.0f), 200.0f) / 100.0f;
    float target = fminf(fmaxf(subject * scale, 0.5f), 500.0f);
    plane_c += plane_follow(target, scale, settle > 0);
    // At rest the plane holds still until its target is 2% away: the depth wobbles a little from frame to frame
    if (settle > 0 || fabsf(target - plane_c) > 0.02f * plane_c) resting = false;
    else if (fabsf(target - plane_c) < 0.003f * plane_c) resting = true;
    if (log_on() > 1 && (cut || frame_no % 15 == 0))
        LOG("[stereo] frame %llu:%s nearest %.1f, near third %.1f, middle %.1f, farthest %.1f; plane %.2f -> %.2f\n", (unsigned long long)frame_no,
            cut ? " a cut," : "", seen[nseen / 24], seen[nseen / 3], seen[nseen / 2], seen[nseen - 1], plane_c, target);
    if (settle > 0) settle--, plane_c = target;
    else if (!resting) plane_c += (target - plane_c) * (1.0f - expf(-dt / 0.35f));
    have = true;
}

void stereo_frame_begin(uint64_t frame, bool shown) {
    static int was;
    // the main camera of the frame that ended
    const Cam *k = cam_main();
    if (k) {
        main_p00 = fabsf(k->m[M_PROJ][0]);
        memcpy(main_pos, k->pos, sizeof main_pos);
        for (int i = 0; i < 3; i++) main_dir[i] = -k->m[M_VIEW][8 + i];
        main_known = true;
        int s = (int)(frame_no % (sizeof shots / sizeof shots[0]));
        shots[s].frame = frame_no, shots[s].y = main_pos[1], shots[s].down = -main_dir[1];
    }
    if (log_on() && frame_on && frame % 300 == 0)
        LOG("[stereo] frame %llu: %d camera%s, screen plane %.2f, eyes +-%.4f, depth %.2f%%\n", (unsigned long long)frame, ncams,
            ncams == 1 ? "" : "s", plane_c, eye_e, 100 * eye_e * main_p00 / plane_c);
    ncams = 0;
    frame_no = frame;
    frame_on = shown ? stereo_mode_wanted() : STEREO_OFF;
    if (frame_on != was) {
        was = frame_on;
        LOG("[stereo] 3D %s\n", stereo_mode_key(frame_on));
    }
    if (!frame_on) return;
    plane_update();
    static float fixed = -2;
    if (fixed < -1) fixed = env_float("LARECOMP_STEREO_EYE", -1);
    float depth = fminf(fmaxf(g_settings.stereo_depth, 0.0f), STEREO_DEPTH_MAX) / 100.0f;
    eye_e = fixed >= 0 ? fixed : main_p00 > 0 ? depth * plane_c / main_p00 : 0;
    if (g_settings.stereo_swap_eyes) eye_e = -eye_e;
    // What an eye sees at a point of the picture lies e (1 - d / C) to the side of what the game's camera sees there, at
    // the distance d: over d, e / C at infinity, nothing at the plane, and past e / C again for what is nearer than C / 2
    float near = nseen && seen_frame + 30 >= frame_no ? fmaxf(seen[0], 0.25f * plane_c) : 0.5f * plane_c;
    both_shift = fabsf(eye_e) / plane_c * fmaxf(1.0f, plane_c / near - 1.0f);
}
