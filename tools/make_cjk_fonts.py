#!/usr/bin/env python3
# Makes third_party/fonts/NotoSansCJK/NotoSans{KR,SC,TC}-Regular-Subset.ttf: the game's Korean and Chinese text where
# the system has no font of those languages the game's font engine can use (Android's have CFF outlines, iOS can't
# read the system's, a Linux may have none; runtime/hle/pl.c, runtime/ui/i18n.mm, issue #1099).
# Each is Google Fonts' Noto Sans KR / SC / TC (SIL OFL 1.1, TrueType outlines) at weight 400, subset to:
#   KR: every Hangul syllable and jamo, KS X 1001's symbols (no Hanja)
#   SC: GB 2312
#   TC: Big5's symbols and level 1 (its common characters)
# plus Latin, punctuation, arrows, enclosed numbers, shapes and full-width forms. No layout tables or hinting.
# usage: pip install fonttools; tools/make_cjk_fonts.py <dir with NotoSansKR[wght].ttf, NotoSansSC[wght].ttf,
#        NotoSansTC[wght].ttf from https://github.com/google/fonts/tree/main/ofl/notosans{kr,sc,tc}>
import os
import sys

from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'third_party', 'fonts', 'NotoSansCJK')


def double_byte(codec, leads, trails):
    s = set()
    for a in leads:
        for b in trails:
            try:
                s.update(ord(c) for c in bytes([a, b]).decode(codec))
            except UnicodeDecodeError:
                pass
    return s


def ideograph(c):
    return 0x3400 <= c < 0xA000 or 0xF900 <= c < 0xFB00


BASE = set()
for lo, hi in ((0x20, 0x7F), (0xA0, 0x180), (0x2000, 0x2070), (0x2190, 0x2200), (0x2460, 0x2500), (0x25A0, 0x2700),
               (0x3000, 0x3040), (0xFF00, 0xFFF0)):
    BASE.update(range(lo, hi))
TRAILS = list(range(0x40, 0x7F)) + list(range(0xA1, 0xFF))
SETS = {
    'KR': BASE | {c for c in double_byte('euc_kr', range(0xA1, 0xFF), TRAILS) if not ideograph(c)} |
          set(range(0x1100, 0x1200)) | set(range(0x3130, 0x3190)) | set(range(0xAC00, 0xD7A4)),
    'SC': BASE | double_byte('gb2312', range(0xA1, 0xFF), TRAILS),
    'TC': BASE | double_byte('big5', range(0xA1, 0xC7), TRAILS),
}

for name, chars in SETS.items():
    f = instancer.instantiateVariableFont(TTFont(os.path.join(sys.argv[1], f'NotoSans{name}[wght].ttf')),
                                          {'wght': 400}, updateFontNames=True)
    o = subset.Options()
    o.layout_features = []
    o.hinting = False
    o.name_IDs = ['*']
    o.notdef_outline = True
    o.drop_tables += ['GSUB', 'GPOS', 'GDEF', 'BASE', 'vhea', 'vmtx', 'VORG', 'STAT', 'DSIG']
    s = subset.Subsetter(o)
    s.populate(unicodes=chars)
    s.subset(f)
    out = os.path.join(OUT, f'NotoSans{name}-Regular-Subset.ttf')
    f.save(out)
    print(f'{out}: {f["maxp"].numGlyphs} glyphs, {os.path.getsize(out)} bytes')
