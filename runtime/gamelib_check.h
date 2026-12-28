// Is a game code library (Android, Linux: ELF) whole? Its function tables are pointers the loader fills in, one
// relocation each. On Android, zig 0.17's linker (lld) running on several threads left out the relocations of whole
// files and still reported success: a pointer without one stays NULL, and the game died at PLAY or later with "no
// function at ...". Reads the file only, nothing of it runs. Used before a new library is installed (gamebuild.c) and
// before one is loaded (gamelib.c).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline void *gamelib_check_read(FILE *f, uint64_t at, uint64_t size) {
    if (!size || size > (64u << 20) || fseek(f, (long)at, SEEK_SET) != 0) return NULL;
    char *p = (char *)malloc((size_t)size + 1);
    if (p && fread(p, 1, (size_t)size, f) != size) { free(p); p = NULL; }
    if (p) p[size] = 0;  // (a string table ends in one anyway)
    return p;
}

// How many of the tables' pointers have no relocation: 0 = whole, -1 = can't tell (not ELF, no symbols, packed
// relocations). The tables: main_fn_ptrs and sdk_fn_ptrs (gen.py / lasgen), and lasgame_tables' own (gamelib_entry.c:
// its first word is the ABI number).
static inline long gamelib_missing_pointers(const char *path) {
    typedef struct { uint32_t name, type; uint64_t flags, addr, offset, size; uint32_t link, info; uint64_t align, entsize; } Sec;
    typedef struct { uint32_t name; uint8_t info, other; uint16_t shndx; uint64_t value, size; } Sym;
    typedef struct { uint64_t offset, info, addend; } Rela;
    static const char *const names[3] = {"main_fn_ptrs", "sdk_fn_ptrs", "lasgame_tables.t"};
    struct { uint64_t addr, words; uint8_t *have; } tab[3] = {{0, 0, NULL}, {0, 0, NULL}, {0, 0, NULL}};
    unsigned char h[64];
    long missing = -1;
    Sec *sec = NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    if (fread(h, 1, sizeof h, f) != sizeof h || memcmp(h, "\177ELF\2\1", 6)) goto done;  // (64-bit, little-endian)
    {
        uint64_t shoff;
        uint16_t shentsize, shnum;
        memcpy(&shoff, h + 0x28, 8), memcpy(&shentsize, h + 0x3a, 2), memcpy(&shnum, h + 0x3c, 2);
        if (shentsize != sizeof(Sec)) goto done;
        sec = (Sec *)gamelib_check_read(f, shoff, (uint64_t)shnum * sizeof(Sec));
        if (!sec) goto done;
        for (int i = 0; i < shnum; i++) {
            if (sec[i].type == 19 || sec[i].type == 0x60000002) goto done;  // (SHT_RELR, SHT_ANDROID_RELA: packed)
            if (sec[i].type != 2 || sec[i].link >= shnum) continue;         // (SHT_SYMTAB)
            const Sec *ss = &sec[sec[i].link];
            Sym *sym = (Sym *)gamelib_check_read(f, sec[i].offset, sec[i].size);
            char *str = (char *)gamelib_check_read(f, ss->offset, ss->size);
            for (uint64_t k = 0; sym && str && k < sec[i].size / sizeof(Sym); k++)
                for (int t = 0; t < 3; t++)
                    if (!tab[t].have && sym[k].name < ss->size && sym[k].size >= 8 && sym[k].size < (64u << 20) &&
                        !strcmp(str + sym[k].name, names[t])) {
                        tab[t].addr = sym[k].value, tab[t].words = sym[k].size / 8;
                        tab[t].have = (uint8_t *)calloc(1, (size_t)tab[t].words);
                    }
            free(sym), free(str);
        }
        if (!tab[0].have || !tab[1].have) goto done;
        for (int i = 0; i < shnum; i++) {
            if (sec[i].type != 4 || !(sec[i].flags & 2) || !sec[i].size) continue;  // (SHT_RELA, for the loader)
            Rela *r = (Rela *)gamelib_check_read(f, sec[i].offset, sec[i].size);
            if (!r) goto done;
            for (uint64_t k = 0; k < sec[i].size / sizeof(Rela); k++)
                for (int t = 0; t < 3; t++)
                    if (tab[t].have && r[k].offset >= tab[t].addr && r[k].offset - tab[t].addr < tab[t].words * 8)
                        tab[t].have[(r[k].offset - tab[t].addr) / 8] = 1;
            free(r);
        }
        missing = 0;
        for (int t = 0; t < 3; t++)
            for (uint64_t k = t == 2; tab[t].have && k < tab[t].words; k++) missing += !tab[t].have[k];
    }
done:
    for (int t = 0; t < 3; t++) free(tab[t].have);
    free(sec);
    fclose(f);
    return missing;
}
