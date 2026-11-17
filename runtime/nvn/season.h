// The Cosmetics tab's Season row (issue #831): a fixed season fills the Leaves, Grass and Sand rows; Cycle goes round
// the seasons as you play (runtime/nvn/season_cycle.c), fading the overworld's colours from one to the next
// (recolour_seasons.c). Weather "On" picks the weather from the season (weather_cycle.c).
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { SEASON_SPRING, SEASON_SUMMER, SEASON_AUTUMN, SEASON_WINTER, N_SEASONS };

// The seasons' Leaves, Grass and Sand picks (palette: COL_DEFAULT, Orange 2, Gold 3, Brown 4, Pink 9, White 10): Spring
// cherry blossom, Summer the game's own, Autumn orange / gold / gold, Winter bare brown leaves on white ground (the
// snow cover whitens the tree tops while it snows: user 2026-11-17)
extern const int g_season_preset[N_SEASONS][3];

bool season_cycle_on(void);  // the seasons go round: Season: Cycle, the seed's weather cycle (or LARECOMP_SEASON=cycle)
// The season showing now: Cycle's, else the one the Leaves / Grass / Sand rows match (-1: none of them)
int season_current(void);
// The colours of the seasons going round: the season fading out, the one coming in and how far (0..1, eased; from ==
// to: no change on). False: none (not going round, or a seed's own cosmetics keep their colours).
bool season_blend(int *from, int *to, float *t);
// Whether row `row` (0 leaves, 1 grass, 2 sand) takes the seasons' colours ("Follow cycle"), else its own
bool season_row_follows(int row);

void season_tick(void);   // game thread, every frame (runtime/nvn/weather.c)
void season_scene(void);  // a scene composite was drawn: the clock runs (weather_cycle_scene)
void season_save_read(const char *path, uint64_t addr, int64_t off, int64_t size);     // services/fs.c
void season_save_written(const char *path, uint64_t addr, int64_t off, int64_t size);
