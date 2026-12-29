// ASTC textures decoded on worker threads (GPUs without ASTC: desktop AMD and NVIDIA).
// The render thread queues a texture level's blocks, cut into bands, and goes on; the bands write into the transient
// memory the level's copy reads from. The submission that holds the copy waits for them (record.c submit_run), so
// the GPU never sees a level half written.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct DecodeGroup DecodeGroup;  // the levels queued for one submission

// (render thread) Decodes blocks (malloc'd: freed here once done) into out, now if the level is small, else on the
// workers (true). Arguments as astc_decode_ldr's.
bool decode_pool_astc(uint8_t *blocks, uint32_t w, uint32_t h, uint32_t bw, uint32_t bh, bool srgb, uint8_t *out);
// (render thread) What was queued since the last call, for the submission being made. NULL: nothing.
DecodeGroup *decode_pool_take(void);
// (any thread) Until all of g is decoded; this thread takes bands too. Frees g. NULL: returns at once.
void decode_pool_wait(DecodeGroup *g);
