# Mods

A mod changes files the game reads: textures, models, music, text. You set mods up on the start screen, under
**Mods**. Changes take effect the next time the game starts.

## For players

- **Add a mod:** Mods > Add mod... and pick its .zip, or put the mod's folder in the `mods` folder (Mods > Open mods
  folder). It goes to the top of the list, turned on. Adding a .zip works on macOS, Windows and Linux for now. On
  Android, iPhone and iPad, put the folder in `mods` in the data folder (see "Where files live" in the README).
- **Turn it on or off, or change the order:** pick the mod in the list. When two mods change the same file, the one
  higher in the list wins. The mod's description says which mods it overlaps with.
- **Remove it:** pick the mod, then Remove. This deletes its folder.
- **Randomizer seeds:** a seed's own files win over a mod's, so a seed always plays as it was made.
- **If the game crashes with mods on,** the crash window names them. Turn them off in Mods and try again without
  them. Please don't report a crash as a ReAwakening bug before checking that it happens without mods too.

Mods made for Switch emulators work as they are: ReAwakening finds their `romfs` folder, also a few folders down (for
example `atmosphere/contents/<program ID>/romfs`). Their `exefs` code patches aren't used yet.

## For mod makers

A mod is a folder:

```
My Mod/
  mod.json        (optional)
  romfs/          the files the mod replaces or adds, at their paths in the game's RomFS
```

`mod.json` (every entry is optional):

```json
{
  "name": "My Mod",
  "version": "1.0",
  "author": "you",
  "description": "One or two sentences for the Mods page.",
  "game": ["1.0.0", "1.0.1", "1.1.0"],
  "gameplay": false
}
```

- `name`: shown in the list. Without it, the folder's name is used.
- `game`: the game versions the mod is made for. On any other version the mod is listed as "Not used" and isn't
  loaded. Leave it out if the mod works on every version.
- `gameplay`: true if the mod changes how the game plays, not only how it looks or sounds.

Files:

- A file at a path the game has replaces it. A file at a new path is added, but only into a folder the game already
  has. A file in a new folder is skipped, and the log says so.
- Movies (`region_common/movie/*.webm`) can be replaced too.
- Share a mod as a .zip of its folder. Don't put the game's own files in it unchanged: they're the player's already.

`lasrecomp.log` lists each mod that was on, with its version and how many files it gave the game (`[mods]` lines).
