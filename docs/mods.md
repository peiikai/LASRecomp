# Mods

A mod changes files the game reads: textures, models, music, text. You set mods up on the start screen, under
**Mods**. Changes take effect the next time the game starts.

## For players

- **Add a mod:** Mods > Add mod... and pick its .zip, or put the mod's folder in the `mods` folder (Mods > Open mods
  folder). It goes to the top of the list, turned on. On Android, iPhone and iPad, Add mod... opens the system's
  file picker; the folder can also go into `mods` in the data folder by hand (see "Where files live" in the README).
- **Update a mod:** add the new version's .zip the same way. It takes the old version's place in the list and stays on
  or off as it was. The whole folder is replaced, so changes you made in it yourself are gone. The zip (or the one
  folder in it) has to have the same name as the mod's folder. With another name it's added as a second mod: remove
  the old one then. If the mod doesn't say its name, or says another one, you're asked first: replace the mod you
  have, or keep both.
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

- `name`: shown in the list. Without it, the folder's name is used. Names and descriptions can be in any language the menus
  have a font for, Arabic included (joined and right to left).
  Keep it the same in every version of the mod, and put the version in `version`: that's how an update is recognised.
  Keep the folder's name the same too.
- `game`: the game versions the mod is made for. On any other version the mod is listed as "Not used" and isn't
  loaded. Leave it out if the mod works on every version.
- `gameplay`: true if the mod changes how the game plays, not only how it looks or sounds.

Files:

- A file at a path the game has replaces it. A file at a new path is added, but only into a folder the game already
  has. A file in a new folder is skipped, and the log says so.
- Movies (`region_common/movie/*.webm`) can be replaced too.
- Share a mod as a .zip of its folder. Don't put the game's own files in it unchanged: they're the player's already.

`lasrecomp.log` lists each mod that was on, with its version and how many files it gave the game (`[mods]` lines).

## Language mods

A language mod is a translation. It works like any other mod, plus a few things ReAwakening works out from its files.
A mod counts as one when it replaces at least about half of one language's message files (6 or more) and no other
language's (US and UK English count as one language, as do the two Spanish and the two French), or when its
`mod.json` names its language. A mod that edits a few lines, or text in several languages, is an ordinary mod and
doesn't change the game's language.

- **The language it replaces.** Put its message files (`.msbt`) in one of the game's language folders, under the same
  paths as the game's: `romfs/regionUS/USen/message/` for US English, `romfs/regionEU/EUfr/message/` for French, and so
  on. While the mod is on, the game plays in that slot whatever Settings > Language says, so the translation always
  shows. ReAwakening's own menus keep the player's menu language. Turn the mod off and the game is back in the
  player's language. If several language mods are on, the one highest in the list is used.
- **Right-to-left text.** Text with Arabic letters is joined and laid out right to left (wrapping, mixed English words,
  numbers and buttons included). Write it as you'd type it: plain Arabic letters, first letter first. Text made for the
  console, with each line already joined and reversed, is recognised too and drawn as stored, so its own line breaks
  have to fit. Don't mix the two in one mod. Other right-to-left scripts (Hebrew) aren't supported yet: such a mod is
  listed as "Not used".
- **The font.** A `.ttf` in the mod's folder (or next to its `romfs` folder) becomes the font for the game's text, and
  for Chinese or Korean slots that language's font too. It needs TrueType outlines (`glyf`; most `.otf` files have CFF
  outlines, which the game can't draw), at most 32 MB, a space, □ (U+25A1) and, for Arabic, every presentation form
  the text is drawn with, in its character map. A left-to-right mod without a font keeps the game's usual fonts. Many Arabic fonts only reach
  those forms through OpenType features, which the game doesn't use. An Arabic mod without a font uses one that has
  every form it needs (Arial where the system has it, else the DejaVu Sans that comes with ReAwakening).

If its font can't be used or lacks characters its text needs, the mod is listed as "Not used" with the reason, the game
keeps its own text, and `lasrecomp.log` lists the missing characters. Optionally, name the language in `mod.json`: `"language": "العربية"`.

Code patches (`exefs`) that some console packs bring for their own right-to-left support aren't needed and aren't
applied. Right-to-left layout and the text and font checks are 7akeem0's work (#1024, #1095).
