#pragma once
#include <stdint.h>
// Achievement events the save can't show, watched on the game thread (runtime/hle/ach_events.c). A Rule::Event rule
// (runtime/achievements.h) names its event in `offset`.
enum {
    ACH_EV_BEETLES,       // both Hardhat Beetles left of Tail Cave's entrance (08C) defeated at once
    ACH_EV_SWAMP,         // Bow-Wow ate every Goponga Flower in one clean visit to the swamp
    ACH_EV_BOMB_ARROWS,   // Master Stalfos's first fight (Catfish's Maw 05F) won with Bomb Arrows
};
#ifdef __cplusplus
extern "C" {
#endif
uint32_t ach_events_take(void);  // event bits raised since the last call (cleared)
#ifdef __cplusplus
}
#endif
