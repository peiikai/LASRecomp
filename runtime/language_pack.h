// A pack overlays existing RomFS paths and supplies the Standard font for one boot.
#pragma once
#include <stdbool.h>
#include <stddef.h>

void language_pack_select(const char *code);
bool language_pack_file(const char *relative, char *out, size_t cap);
bool language_pack_arabic(void);
