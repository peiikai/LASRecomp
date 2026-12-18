#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace achievements {
constexpr size_t SaveSize = 0x5ee0;
enum class Badge { Heart, Shell, Figurine, Music, Sword, Shield, Trade, Upgrade, Bottle,
                   Dungeon, Fish, Prize, Rapids, Moon, Hidden };
// The list's categories, in order (the menu's tabs)
enum class Section { Story, Collection, Challenge, Misc, Missable, Randomizer, Trophies, Count };
struct Rule {
    const char *id, *title, *description;
    unsigned offset, bytes;
    uint64_t mask;
    unsigned target;
    // Live: earned during play only (achievements_live_tick), the save shows nothing; Deathless: the flag set with no
    // death on this file; Event: earned when the game-thread watcher raises event `offset` (runtime/ach_events.h)
    enum Mode { Count, Bits, Equal, Hearts, AtLeast, Dungeons, Live, Deathless, Event, Rando, Set } mode;  // (Set: every rule of section `offset`, 99 = every rule but the Trophies)
    Badge badge;
    Section section;
    // Bits only: also met when all of alt_mask is set at alt_offset (for a flag the game clears later)
    unsigned alt_offset = 0;
    uint64_t alt_mask = 0;
    // Live only: the level the challenge is in. Its flag (offset / mask, and alt_offset / alt_mask when set) turning
    // on during an attempt earns it. An attempt starts when Link enters a room, or the area when whole_level is set;
    // the area is then "Level" or "Level:room,room" entries joined by '|' (rooms as in Field_13O -> 13O).
    const char *level = nullptr;
    bool whole_level = false;
    bool unhurt = true;         // no health lost during the attempt
    uint32_t no_equip = 0;      // item bits (0x5568 numbering) never put on X or Y during the attempt
    bool fresh = false;         // none of the flag bits (and alt bits) set when the attempt started (one visit)
    unsigned unless_offset = 0;  // not earned while any of unless_mask is set there
    uint64_t unless_mask = 0;
};
const std::vector<Rule> &catalog();
unsigned progress(const Rule &rule, const uint8_t *save);
class Tracker {
public:
    bool open(const std::string &path);
    void baseline();
    std::vector<size_t> sample(const uint8_t *save, size_t size);
    bool unlocked(size_t index) const;
    bool award(size_t index);  // a Live rule met during play: recorded unless already earned
    std::vector<size_t> recent() const { return {order_.rbegin(), order_.rend()}; }  // earned, newest first
    bool reset();  // forget every unlock; the next save opened is imported again
    bool imported() const { return imported_; }
    void hold_import(bool hold) { hold_import_ = hold; }  // (after a reset: wait for the next save load)
    const std::string &error() const { return error_; }
private:
    std::string path_, error_;
    std::vector<bool> earned_, seen_;
    std::vector<size_t> order_;  // earned rules in the order they were earned (the history's order)
    std::array<uint8_t, 16> uuid_{};
    bool ready_ = false, writable_ = false, imported_ = false, hold_import_ = false;
    bool import_save(const uint8_t *save);
    bool record(size_t index);
};
}
