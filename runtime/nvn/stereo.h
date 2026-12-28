// Stereoscopic 3D: the scene from two cameras, one per eye (stereo.c; docs/stereo-3d.md).
#pragma once
#include <stdbool.h>
#include <stdint.h>

int stereo_mode_wanted(void);  // STEREO_* (runtime/settings.h): the setting, or LARECOMP_STEREO

// ---- the frame (the render thread)
// Before a frame's first list: takes the settings, forgets the last cameras. shown: the display can show two pictures now
void stereo_frame_begin(uint64_t frame, bool shown);
int stereo_on(void);            // the mode (STEREO_*) the frame being translated is drawn for two eyes in; 0: flat
bool stereo_have_camera(void);  // ... and a camera was found in it

// A uniform block of size bytes at src, of which the game bound `whole` bytes (the camera's matrices may lie past what the
// shader reads). True: it holds a camera's matrices, and left / right (size bytes each) got the eyes' versions of it;
// both: the version for compute work whose results both eyes use: the game's own camera, and in the projection's
// horizontal shift (0 in the game's) how far, in clip units, what the eyes see through a part of the picture reaches
// beyond what the game's camera sees through it (maxwell/translate.c light_tiles_fix).
bool stereo_patch(const void *src, uint32_t size, uint32_t whole, void *left, void *right, void *both);

// ---- the screen plane
// The depth buffers a frame's draws with a camera go to, for finding the scene's (images: exec.c's textures).
typedef struct { struct { void *image; uint32_t w, h, draws; } of[8]; int n; } StereoDepths;
void stereo_depth_draw(StereoDepths *d, void *image, uint32_t w, uint32_t h);
void stereo_depth_forget(StereoDepths *d, const void *image);  // (the image is gone)
void *stereo_depth_scene(const StereoDepths *d);               // NULL: none
// The scene's depth as distances along the view, sorted, nearest first (n samples of a grid over the picture's middle),
// from the picture of `frame`: what the automatic convergence goes by.
void stereo_depth_note(const float *dist, int n, uint64_t frame);
// The projection terms of the frame's main camera, for turning its depth into distances: ndc z = -a + b / distance. false:
// the frame has no camera
bool stereo_depth_terms(float *a, float *b);
// What is in effect (the menu's readout, logs): the screen plane's distance and the eyes' offset, in the game's units
void stereo_status(float *convergence, float *eye);
