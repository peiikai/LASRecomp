// The driver's own switches from Settings > System > Driver variables (Android; g_settings.driver_env): NAME=value pairs
// with spaces, tabs or ';' between them, or a ',' that comes before another NAME= (a pasted "TU_DEBUG=nolrz,FD_X=1" is
// two; a value's own commas stay: "TU_DEBUG=nolrz,noubwc"). For a driver bug that a known switch works around, on a
// phone where nobody can set an environment variable. The app's own switches (LARECOMP_*) and the loader's (LD_*) are no
// driver's and are left out. No GPU here: tools/test_driver_env.c. From LASRecompAndroid by mamcjr (MIT).
#ifndef DRIVER_ENV_H
#define DRIVER_ENV_H
#include <stdbool.h>
#include <string.h>

static inline size_t driver_env_name(const char *s) {  // the length of the NAME of a NAME= that starts here, else 0
    size_t n = 0;
    while ((s[n] >= 'A' && s[n] <= 'Z') || (s[n] >= 'a' && s[n] <= 'z') || s[n] == '_' || (n && s[n] >= '0' && s[n] <= '9')) n++;
    return s[n] == '=' ? n : 0;
}

// The next pair at *p (cut out of the text, which is changed), *p after it. false: no more. What isn't a pair is skipped.
static inline bool driver_env_next(char **p, char **name, char **value) {
    for (char *s = *p; *s;) {
        while (*s == ' ' || *s == '\t' || *s == ';' || *s == ',') s++;
        char *start = s;
        while (*s && *s != ' ' && *s != '\t' && *s != ';' && !(*s == ',' && driver_env_name(s + 1))) s++;
        if (*s) *s++ = 0;
        *p = s;
        size_t n = driver_env_name(start);
        if (!n || !strncmp(start, "LARECOMP_", 9) || !strncmp(start, "LD_", 3)) continue;
        start[n] = 0;
        *name = start, *value = start + n + 1;
        return true;
    }
    return false;
}
#endif
