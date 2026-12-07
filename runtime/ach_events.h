#pragma once
#include <stdint.h>
// Achievement events the save can't show, watched on the game thread (runtime/hle/ach_events.c). A Rule::Event rule
// (runtime/achievements.h) names its event in `offset`.
enum {
    ACH_EV_BEETLES,       // both Hardhat Beetles left of Tail Cave's entrance (08C) defeated at once
    ACH_EV_SWAMP,         // Bow-Wow ate every Goponga Flower in one clean visit to the swamp
    ACH_EV_BOMB_ARROWS,   // Master Stalfos's first fight (Catfish's Maw 05F) won with Bomb Arrows
    ACH_EV_GHINI,         // the graveyard's four Ghini in one visit
    ACH_EV_POLS_VOICE,    // Face Shrine's three Pol's Voices by the Ocarina
    ACH_EV_FAIRIES,       // healed by all four Great Fairies in one session
    ACH_EV_GHOST_ESCORT,  // the Ghost at his house and his grave in one session
    ACH_EV_WELL_MARIN,    // into Mabe's well with Marin
    ACH_EV_RAFT_RUPEES,   // 100 Rupees on one raft ride
    ACH_EV_OWLS,          // all nine overworld owl statues read in one session
};
#ifdef __cplusplus
extern "C" {
#endif
uint32_t ach_events_take(void);  // event bits raised since the last call (cleared)
#ifdef __cplusplus
}
#endif
