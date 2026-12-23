# Local achievements (development)

This branch adds 128 local achievements for vanilla Link's Awakening.
The five-shell unlock and the eight activity rules have been smoke-tested in gameplay on macOS/Metal. No account or network service is involved.

## Behavior

The renderer polls `GA(LIVE_SAVE)` ten times per second, evaluates the catalog, and queues newly earned
achievements. It does not wait for the game to save. Unlocks are written to `achievements-las-v1.log` in the
data folder, separate from Nintendo saves. They apply to this game's local installation across its save slots.
A history read failure disables tracking for the session rather than replacing unreadable progress. Failed
writes are logged and remain eligible for another attempt; no popup is shown until the write succeeds.

Achievements count for the whole app: all save slots share one history. The first save opened with no history
is imported once, silently: everything it already meets is unlocked, and an `IMPORTED` line marks the history.
Other saves are never imported. The reset corner of the Achievements page (with a confirmation) clears the
history; the next save loaded after that is imported again (not the one already open).

After the import, opening a save establishes a baseline: existing items do not unlock achievements. A save's UUID identifies a
new playthrough; full save reads are matched to the live UUID, body CRC and achievement progress to recognize
reloads of the same playthrough. Tracking also rebases when leaving gameplay or rebooting. Already satisfied
baseline rules stay suppressed for that session, even if an item disappears and is reacquired. Earned IDs
persist across restarts and cannot award twice. Loading a new game allows previously unearned rules again.

Popups are off by default (vanilla). Players turn them on with **Achievement Notifications** in Settings > Interface > Notifications,
or on the first-start question that follows the aspect ratio pick. With popups off, unlocks are still recorded and
listed in the menu. A popup lasts about four seconds in the menu's theme colors: the badge circle fades in,
widens into a banner, holds for reading, then narrows and fades. Whole letters disappear from right to left as
the inner edge reaches them. Popups queue and wait while the ReAwakening menu or keyboard is open.

Nothing is awarded while the ReAwakening menu is open, since it holds the save editor. Tracking takes a new baseline
when the menu closes, so save-editor changes do not unlock anything. The Cheats page refills health, ammo and
rupees. Rupee Hoarder is the only rule on rupees: the tracker doesn't see rupees while Infinite rupees is on.
The menu and popup share original badges for each achievement category. Locked badges use muted colors,
and a lock badge keeps the hidden story achievement a surprise.

## Implemented rules

Stable IDs from LA-001 to LA-146 are in `runtime/achievement_rules.inc`. IDs that were removed are not reused:

- Heart Pieces: 1, 16 and all 32.
- Maximum hearts: 10 and 20.
- Seashells: 1, 20, 40 and all 50.
- Each figurine and all 10; each instrument and all 8; each song and all 3.
- Eleven equipment acquisitions/upgrades.
- Four trading-item acquisitions (current item, not proof of completing a particular quest event).
- Three capacity upgrades and owning 1, 2 and 3 bottles.
- Thirteen from the RetroAchievements set (LA-081 to LA-093): the Shield from Tarin, the Sleepy Toadstool, the
  first Magic Powder, the Tail Key, all 5 dungeon keys, buying Bombs, Secret Medicine, the Shovel and the Bow,
  reviving the Flying Rooster, the Southern Face Shrine mural, 9999 Rupees, and every Map, Compass and Stone Beak.
- Koholint Cartographer (LA-094): every one of the island map's 23 regions visited (the map's own region flags).
- Teleport Guru (LA-095): all 4 warp pedestals activated. The save keeps one bit per warp point at 0x5578, in
  `WarpPoint.gsheet` order: 0-3 are the pedestals, 4-9 the spots Manbo's Mambo and the rock-covered holes add.
- Dungeon Cartographers (LA-107 to LA-115): every room of each dungeon entered (the Wind Fish's Egg has none).
  Each dungeon record keeps a room bitmap at +8 (see [save-format.md](save-format.md)); the room list is the
  dungeon's level files, which match `UiDungeonArea.gsheet`. A side-view room marks every cell it covers, except
  the ones named with L/U (Angler's Tunnel 04AL/04AU, Eagle's Tower 05HL), which mark cell 01A, so those two
  rules count bit 0 in their place.
- Challenges (LA-116 to LA-119, Missable): the Grim Creeper without damage; both Dream Shrine chests in one visit
  without damage (Inception); Bow-Wow rescued from the Moblin hideout without damage and without Roc's Feather or the
  Shield on X or Y; the Angler's Tunnel Nightmare Key without the Flippers.
- Area challenges (LA-120 to LA-123, Missable): the Angler Key without damage in Yarna Desert, the Face Key without
  damage in the Ancient Ruins, the Slime Key without damage after coming out of the cave behind Richard's villa, and the
  last Golden Leaf without damage since entering the Kanalet Castle grounds. Leaving the area and coming back retries.
  The areas' overworld rooms are the game's own map regions, found by placing Link in each room in a test copy.
- Event challenges (LA-124 to LA-126): both Hardhat Beetles left of Tail Cave's entrance defeated at once (Challenge);
  Bow-Wow eating all 9 Goponga Flowers in one visit to the swamp without damage and without pressing A, B, X or Y
  (Missable; leaving the swamp retries); Master Stalfos's first fight in Catfish's Maw won with a Bomb Arrow fired in
  the room in the last ten seconds (Missable). These are watched on the game thread by `runtime/hle/ach_events.c`
  from the level's placed enemies, by their keys in the level files: an enemy counts as defeated when it leaves the
  level's actor list while awake and near Link (a room two or more away unloads its enemies, which first fall
  asleep). The beetles count when both go within a quarter of a second of each other. A Bomb Arrow is an arrow made
  while both item buttons are pressed with the Bow and Bombs on them. RetroAchievements counts 15 swamp enemies; the
  Switch swamp has 9 Goponga Flowers and 6 Piranhas in the water, and this rule counts the flowers.
- More from the set (LA-127 to LA-134): the five chests of the Tal Tal Mountain cave room (save flags 617-621); the
  graveyard's four Ghini in one visit; Face Shrine's three Pol's Voices, each within ten seconds of a press of the
  Ocarina's button; healed to full by all four Great Fairies (the three fountains and the one in the Mysterious
  Forest) in one session; the Ghost along at his house and his grave in one session; into Mabe's well with Marin
  along; 100 Rupees on one raft ride (from leaving the ticket hut to the next level); all nine overworld owl statues
  in one session (their examine event requests). A session runs from loading the save.
- Dialogue (LA-135 to LA-146) is matched by the label of each message shown: a hook at the start of the game's
  lookup of a message by its label (`MSG_LABEL_SITE`, main+0x10aaf5c; 1.0.1 / 1.1.0: main+0x10ab02c) hands the
  label to `ach_events.c`, which compares it with the labels the event flows use. One line is enough for the talking
  trees, the Yarna skull, Kiki vs. Bow-Wow, Richard and Bow-Wow, powder on the Ghost's grave (its only entry plays the
  powder), the Trendy Game owner's line after Marin plays (`AngryGameCreek`) and the Trendy Game closing. Bow-Wow's bark at a buried treasure
  (`BowwowDigHole`) only arms LA-140: it unlocks when a Secret Seashell or Heart Piece is dug up in that level with
  Bow-Wow still along, within five minutes. The hippo's three
  lines count in one visit to the house; Marin's note, the beach and the cliff count in one session. Any of her
  dungeon-exit lines counts for LA-144 and any of her pot lines for LA-145 (each set has a 1 in 64 line). `LARECOMP_ACH_LIVE_LOG` logs every label shown.
- LA-147 to LA-153: the Cukeman's four lines (`Nomos1`-`Nomos4`, shown in turn) without leaving the screen; the
  Walrus's `Lv4WalrusWithMarin`, which only the Ballad of the Wind Fish shows once he is awake; a Guardian Acorn and a
  Piece of Power at once (Link's buff byte, actor +0x640, switching straight from one to the other); the raccoon
  rescued (RescueTarin) while the witch has never made powder from a Sleepy Toadstool (MagicPowderFirstMessage) and
  none is held; two songs by name through a hook on the game's song call (`BGM_PLAY_SITE`): a secret file name's song
  (`BGM_ZELDA_NAME`, `BGM_TOTAKEKE_SONG`, `BGM_MARINE_NAME`, counted once a file is in play) and `BGM_RICHARD_230`,
  which Richard's house plays after 150 s; and a cucco calling its flock (`CUCCO_ATTACK_SITE`).
- Randomizer tab (LR-001 to LR-040, runtime/hle/rando_ach.c): the only achievements a seed can earn; vanilla rules
  still never count in a seed. Each row is the seed beaten (the run timer's ending: the Wind Fish or the Triforce
  hunt) with the active seed's settings matching the row; the tab lists them easiest first. Three
  things the seed can't tell are marker files in its folder: `ach_hint_sheet_used`, `ach_tracker_used` (the check
  tracker is an app setting) and `ach_save_edited` (a Save Editor change, a one-time cheat, or an always-on cheat
  left on; it rules the whole seed out). Glass Cannon (LR-041) needs the seed's own One-hit KO (Fun and Wacky), which
  the Gameplay setting can't turn off in that seed. Nowhere to Put Them (LR-042) needs the seed's Wallet option.
- Untouchable (LA-154, Challenge, runtime/hle/nohit.c): the game beaten on a file followed from a new game and never hit. The
  first hit, cheat or Save Editor change marks the file's UUID in `achievements-nohit.log` at once, so reloading an
  earlier save of it doesn't help.
- "Not possible" notes: the list marks rows the save in play can no longer earn (Untouchable once the file is out,
  A Dream Come True after a death, The Shroomless Raccoon once the witch has made powder, a toadstool is held or the
  raccoon is already rescued), and in a seed the Randomizer rows it has lost: all of them after the Save Editor or a cheat, No Help Wanted after
  the Hint Sheet, Off the Grid after the tracker (`rando_ach_ruled_out`). Rows whose settings just don't match stay plain.
  `LARECOMP_ACH_TAB=<n>` opens the page on tab n, for tests.
- Trophies (LT-001 to LT-007, Rule::Set): every achievement of a tab, and one for every achievement there is; the
  overlay checks them whenever something is earned.
- Not brought over: the photo achievements (no Switch photos), the Master Stalfos and Gohma mini-boss mashers
  (skipped), and You Monster! (Mabe Village's animals can't be hurt on Switch).
- Missable (LA-096 to LA-105): each dungeon boss and the Evil Orb beaten without taking damage, and all Shadow
  Nightmare forms without damage. The Shroomless Raccoon (LA-150) is Missable too, since making powder from a Sleepy
  Toadstool before the raccoon rules it out for that file.
- A Dream Come True (LA-106, Challenge): waking the Wind Fish without dying once. It sits just above Untouchable.

The no-damage boss rules and the challenges are earned live, not from the save. A rule's attempt starts when Link
enters a room, or its area for the whole-area rules (Inception, the Bow-Wow rescue, Swimming Not Required and the area
challenges). From then on
lost health and every item put on X or Y are noted. Every frame the game thread notes the room Link is in
(a 15 x 12 cell of his level, the rooms' own grid) and his health. When a boss's defeat flag (the first switch of
its level actor, the one that opens the boss door; the second is the intro's DemoClear flag) turns on in that
boss's level while Link has not lost health since he entered his room, the rule is earned. Leaving the room, a
fall or a game over is a new try. Nothing is earned while the ReAwakening menu is open, in randomizer sessions,
or from an imported save. A Dream Come True reads the death count (0x5384) with the Wind Fish awake.
Checked in game: in Moldorm's room the defeat flag earned it while Link was unhurt and not after a hit, and a
game over counted one death.

Many titles come from the RetroAchievements set for Link's Awakening DX by Spaghety, SporyTike and others
(https://retroachievements.org/game/5371). Achievements that match one of theirs use its title. The game's
flags behind them come from `GlobalFlags.gsheet` and were checked against the event flows that set them. The
Sleepy Toadstool is gone once traded, so that rule also accepts the first Magic Powder flag. Secret Medicine
counts while held.

Open **Achievements** from the ReAwakening menu to see the total unlocked. Tabs at the top (Recent, then the categories
Story, Collection, Challenge, Misc and Missable; L / R or Q / E switch them) pick what is listed. Recent lists every earned
achievement, newest first. Each rule's category follows its badge in its row. Each
achievement is a card the controller cursor can move through.
When a vanilla save is loaded, collection goals show current progress in that save. The final story achievement
stays hidden until earned. Randomizer sessions
are excluded because collection totals and acquisition semantics can differ. This is not a competitive or anti-cheat system.

The eight activity and story rules reward meeting the Color Dungeon guards, claiming the Fairy Queen's reward,
landing a small or big fish, earning the 150 cm fishing reward, winning the Yoshi Doll, clearing Dampé's first
Chamber Dungeon challenge, earning the one-minute Rapids Ride reward, and awakening the Wind Fish.

Activity flags come from the vanilla game’s event table. The Trendy Game rule uses Yoshi Doll acquisition
as evidence of winning that specific prize. The story rule uses the Wind Fish event’s completion flag,
which marks the post-boss sequence. Deathless, speedrun and no-damage challenges are outside this set.

Inventory fields follow `docs/save-format.md`. Some are code-mapped but not gameplay-validated. Figurine
ownership versus placement/lifetime collection, transient trading items, load timing and simultaneous
acquisitions require targeted in-game checks. Polling may miss an item acquired and consumed between samples.
Guest-state reads follow existing overlays' render-thread convention and are not a transactional game snapshot.

## Validation

The macOS host executable builds successfully with `IOSEXPORT=0` and reports its version on launch.
The tracker sanitizer tests pass. On Apple M1/macOS with game v1.0.0, isolated gameplay tests confirmed:

- Loading a completed save enters gameplay without awarding its existing accomplishments.
- Calling the game’s own AddItem function for a fifth seashell produces LA-018 before the subsequent autosave.
- Captured frames show the circle, expanded banner and whole-letter removal during contraction.
- Restarting and repeating that grant does not award the achievement again. Its journal has one entry.
- A scripted Yoshi Doll grant and seven live event-flag changes produce exactly the eight expected activity unlocks.

These gameplay smoke tests use scripted item grants and flag changes. Natural activity playthroughs and
full gameplay coverage of the catalog are still pending. Vulkan, individual figurine semantics, remaining acquisition paths and same-session reload
edge cases still need gameplay coverage.

`python3 tools/test_achievements.py` builds the production tracker with AddressSanitizer and UBSan and checks
all 80 rules, multi-milestone unlocks, deduplication, reload baselines, UUID changes, ignored high bits, bottles,
persistence, partial journal writes and I/O failures. No game files or real saves are used.

Build with `make -j6 IOSEXPORT=0` to omit the unrelated iOS export dependency. The source-only host build still
requires the player's game files to play. Test both rendering backends before distributing a release.

For gameplay tests, use isolated `LARECOMP_SAVE_DIR` and `LARECOMP_SETTINGS` paths and set
`LARECOMP_ACHIEVEMENTS_FILE` to an isolated history file. Mute with `LARECOMP_NO_AUDIO=1` and
`LARECOMP_NO_MOVIE_AUDIO=1`. Do not use the real progress file for synthetic grant tests.

Validate a completed-save load (no popups), a fresh-file pickup, one acquisition crossing multiple thresholds,
a same-slot reload, a different-slot load, menu pause/resume, resizing, and restart persistence. Existing
`LARECOMP_GIVE_ITEM`, `LARECOMP_POKE_SAVE` and screenshot hooks can help with isolated test cases; they do not
replace confirming natural acquisition events.
