# Arabic language packs

For people making a pack. ReAwakening includes no translations, fonts or game text. Players pick Arabic in Settings >
General > Language and restart.

For now a pack is the folder `languages/ar` in the data folder. The planned mods system will replace that location.

- `font.ttf`: the font for the game's text.
- `romfs/`: message files (`.msbt`) and any other files that replace the game's own, under the same paths.
  `romfs/regionUS/USen/message/System.msbt` has to be there: the pack takes the place of US English.

## Text in reading order

Write the text as you would type it: plain Arabic letters (U+0620 to U+06FF), first letter first. ReAwakening joins the
letters, lays the lines out right to left and wraps them, also with English words, numbers and buttons in between. This
is the format to use for a new pack. Vowel marks are not drawn.

## Text made for the console

Some packs store each line as it looks on screen: letters already in their joined forms (U+FB50 to U+FEFC), in reverse.
ReAwakening recognises these and draws them as stored, without joining, reordering or wrapping anything, so the pack's
own line breaks have to fit.

It looks at how the joined forms fit together in every message in `romfs/regionUS/USen/message`. Each form shows which
side it joins on, so a word only fits in the order it was stored in. A pack counts as made for the console when more of
its words fit backwards than are in reading order. Don't mix the two formats: the whole pack is drawn one way. The log
(`lasrecomp.log`) says how many words of each it found.

## The font

- TrueType outlines (`glyf`). The game can't use fonts with CFF outlines, which most `.otf` files have.
- A space and □ (U+25A1).
- Every Arabic presentation form the text needs, mapped in the font's character map (`cmap`). Many Arabic fonts only
  reach these forms through OpenType features, which the game doesn't use. For text in reading order, that is the
  forms its letters take when joined. For text made for the console, it's the forms it holds.

If one is missing, the game starts in English and the log lists the missing characters.
