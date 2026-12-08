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
    ACH_EV_TALKING_TREE,  // the talking trees (message labels from here on: ach_events.c kMsgSets)
    ACH_EV_DESERT_SKULL,  // the skull in Yarna Desert
    ACH_EV_KIKI_BOWWOW,   // Bow-Wow chases off Kiki
    ACH_EV_RICHARD_BOWWOW,  // Richard won't have Bow-Wow in his house
    ACH_EV_DUST,          // Magic Powder on the Ghost's grave
    ACH_EV_METAL_DOGE,    // a treasure dug up after Bow-Wow barks at it
    ACH_EV_MARIN_CRANE,   // Marin plays the Trendy Game
    ACH_EV_SHOP_CLOSED,   // the Trendy Game owner closes for the day
    ACH_EV_HIPPO,         // all the hippo's lines in one visit
    ACH_EV_MARIN_WORRY,   // Marin's line as Link leaves a dungeon
    ACH_EV_BAD_BOYS,      // Marin's line for a broken pot
    ACH_EV_BEACH_DATE,    // Marin's note, the beach and the cliff in one session
    ACH_EV_CUKEMAN,       // all four of a Cukeman's lines without leaving the room
    ACH_EV_WALRUS,        // the awake Walrus resurfaces for the Ballad of the Wind Fish
    ACH_EV_NUTTY,         // a Guardian Acorn picked up while a Piece of Power is active, or the other way round
    ACH_EV_RACCOON,       // the raccoon powdered before any Sleepy Toadstool reached the witch or the bag
    ACH_EV_NAME_SONG,     // a secret name's song on the file select (Zelda, Totakeke or Marin)
    ACH_EV_COMPOSER,      // the song Richard's house plays after a long wait
    ACH_EV_CUCCOS,        // a cucco calls its flock
    ACH_EV_NOHIT,         // the game beaten on a file that was never hit (runtime/hle/nohit.c)
};  // (at most 64: ach_events_take's bits)
#ifdef __cplusplus
extern "C" {
#endif
uint64_t ach_events_take(void);  // event bits raised since the last call (cleared)
#ifdef __cplusplus
}
#endif
