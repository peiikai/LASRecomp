// Linux AppImage: ReAwakening in the desktop's app menu (runtime/desktop_entry.h). Nothing here touches anything
// outside $XDG_DATA_HOME (~/.local/share), and only the two files named there.
#include "desktop_entry.h"

#if defined(__linux__) && !defined(__ANDROID__)
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

#define MARK "X-ReAwakening-AppImage=1"
#define ENTRY_REL "applications/lasrecomp.desktop"
#define ICON_DIR_REL "icons/hicolor"
#define ICON_REL "icons/hicolor/scalable/apps/lasrecomp.svg"

// ---- small helpers: a growing string, files

typedef struct { char *s; size_t n, cap; } buf_t;
static bool buf_add(buf_t *b, const char *s, size_t n) {
    if (b->n + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 1024;
        while (cap < b->n + n + 1) cap *= 2;
        char *p = realloc(b->s, cap);
        if (!p) return false;
        b->s = p, b->cap = cap;
    }
    memcpy(b->s + b->n, s, n);
    b->n += n;
    b->s[b->n] = 0;
    return true;
}
static bool buf_str(buf_t *b, const char *s) { return buf_add(b, s, strlen(s)); }
static bool buf_chr(buf_t *b, char c) { return buf_add(b, &c, 1); }

// a whole (small) file, NUL-terminated; NULL: missing, unreadable or over max bytes
static char *read_file(const char *path, size_t max, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    buf_t b = {0};
    char tmp[4096];
    size_t n;
    bool ok = true;
    while (ok && (n = fread(tmp, 1, sizeof tmp, f)) > 0) ok = b.n + n <= max && buf_add(&b, tmp, n);
    if (ferror(f)) ok = false;
    fclose(f);
    if (ok && !b.s) ok = buf_add(&b, "", 0);  // (an empty file)
    if (!ok) { free(b.s); return NULL; }
    if (len) *len = b.n;
    return b.s;
}

static bool mkdir_p(const char *dir) {  // (0755, as any app's under ~/.local/share)
    char p[PATH_MAX];
    if (snprintf(p, sizeof p, "%s", dir) >= (int)sizeof p) return false;
    for (char *s = p + 1; *s; s++) {
        if (*s != '/') continue;
        *s = 0;
        if (mkdir(p, 0755) != 0 && errno != EEXIST) return false;
        *s = '/';
    }
    return mkdir(p, 0755) == 0 || errno == EEXIST;
}

// written next to it, then renamed over it: a menu never reads half a file
static bool write_file(const char *path, const char *data, size_t n) {
    char dir[PATH_MAX], tmp[PATH_MAX + 32];
    snprintf(dir, sizeof dir, "%s", path);
    char *sl = strrchr(dir, '/');
    if (!sl || sl == dir) return false;
    *sl = 0;
    if (!mkdir_p(dir)) return false;
    snprintf(tmp, sizeof tmp, "%s.tmp%ld", path, (long)getpid());
    FILE *f = fopen(tmp, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, n, f) == n;
    ok = fclose(f) == 0 && ok;
    if (ok && chmod(tmp, 0644) == 0 && rename(tmp, path) == 0) return true;
    unlink(tmp);
    return false;
}

static bool is_dir(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

// ---- where things are

// $XDG_DATA_HOME, else ~/.local/share (the spec: a relative $XDG_DATA_HOME is invalid and ignored)
static bool data_home(char *out, size_t n) {
    const char *x = getenv("XDG_DATA_HOME");
    if (x && x[0] == '/') return snprintf(out, n, "%s", x) < (int)n;
    const char *h = getenv("HOME");
    if (!h || h[0] != '/' || !strcmp(h, "/")) return false;
    return snprintf(out, n, "%s/.local/share", h) < (int)n;
}
static bool in_data_home(const char *rel, char *out, size_t n) {
    char d[PATH_MAX];
    return data_home(d, sizeof d) && snprintf(out, n, "%s/%s", d, rel) < (int)n;
}

// a path a .desktop file can hold: UTF-8 (the spec's encoding), no control characters
static bool path_ok(const char *p) {
    const unsigned char *s = (const unsigned char *)p;
    while (*s) {
        if (*s < 0x20 || *s == 0x7f) return false;
        int k = *s < 0x80 ? 0 : (*s & 0xe0) == 0xc0 ? 1 : (*s & 0xf0) == 0xe0 ? 2 : (*s & 0xf8) == 0xf0 ? 3 : -1;
        if (k < 0 || (k == 1 && *s < 0xc2)) return false;
        s++;
        for (; k > 0; k--, s++) if ((*s & 0xc0) != 0x80) return false;
    }
    return true;
}

// The AppImage this process runs from ($APPIMAGE) and its mount ($APPDIR), or false. Both are inherited by what an
// AppImage starts (the tarball, a build from source started from one): this binary must be inside the mount, as the
// updater checks it (runtime/update.cpp app_location).
static bool appimage(const char **ai, const char **dir) {
    const char *a = getenv("APPIMAGE"), *d = getenv("APPDIR");
    if (!a || a[0] != '/' || !d || d[0] != '/' || !path_ok(a)) return false;
    if (!getenv("LARECOMP_DESKTOP_TEST")) {
        char rd[PATH_MAX], re[PATH_MAX];
        if (!realpath(d, rd) || !realpath("/proc/self/exe", re)) return false;
        size_t n = strlen(rd);
        if (strncmp(re, rd, n) || (re[n] != '/' && rd[n - 1] != '/')) return false;
    }
    char home[PATH_MAX + 8];  // portable mode: $HOME is "<file>.AppImage.home", the menu would never see it
    snprintf(home, sizeof home, "%s.home", a);
    if (is_dir(home)) return false;
    *ai = a, *dir = d;
    return true;
}

// ---- the entry

// Exec's quoting (Desktop Entry spec, "The Exec key"): the path in double quotes, ", `, $ and \ escaped inside them,
// % doubled; then the string value's own escape, \ as \\.
static bool add_exec(buf_t *b, const char *path) {
    buf_t q = {0};
    bool ok = buf_chr(&q, '"');
    for (const char *s = path; ok && *s; s++) {
        if (*s == '"' || *s == '`' || *s == '$' || *s == '\\') ok = buf_chr(&q, '\\');
        if (ok) ok = *s == '%' ? buf_str(&q, "%%") : buf_chr(&q, *s);
    }
    if (ok) ok = buf_chr(&q, '"');
    for (size_t i = 0; ok && i < q.n; i++) ok = q.s[i] == '\\' ? buf_str(b, "\\\\") : buf_chr(b, q.s[i]);
    free(q.s);
    return ok;
}
static bool add_string(buf_t *b, const char *s) {  // a string value: \ as \\ (no control characters: path_ok)
    bool ok = true;
    for (; ok && *s; s++) ok = *s == '\\' ? buf_str(b, "\\\\") : buf_chr(b, *s);
    return ok;
}

static bool starts(const char *line, const char *key) { return !strncmp(line, key, strlen(key)); }

// The AppImage's own lasrecomp.desktop with Exec / TryExec running it by its path, StartupWMClass and our mark.
// NULL: no such file in the AppImage.
static char *entry_text(const char *ai, const char *appdir) {
    char src[PATH_MAX];
    snprintf(src, sizeof src, "%s/lasrecomp.desktop", appdir);
    char *in = read_file(src, 64 * 1024, NULL);
    if (!in || !strstr(in, "[Desktop Entry]")) { free(in); return NULL; }
    buf_t b = {0};
    bool ok = true, in_main = false, added = false;
    for (char *line = in; ok && *line;) {
        char *nl = strchr(line, '\n');
        size_t len = nl ? (size_t)(nl - line) : strlen(line);
        char *next = nl ? nl + 1 : line + len;
        if (len && line[len - 1] == '\r') len--;
        line[len] = 0;
        if (line[0] == '[') {
            if (in_main && !added) {  // (the main group ends: ours at its end)
                ok = buf_str(&b, "Exec=") && add_exec(&b, ai) && buf_str(&b, "\nTryExec=") && add_string(&b, ai) &&
                     buf_str(&b, "\nStartupWMClass=lasrecomp\n" MARK "\n\n");
                added = true;
            }
            in_main = !strcmp(line, "[Desktop Entry]");
        }
        // (the main group's own Exec / TryExec / StartupWMClass name the program inside the AppImage)
        bool drop = in_main && (starts(line, "Exec=") || starts(line, "TryExec=") || starts(line, "StartupWMClass=") ||
                                starts(line, "X-AppImage-") || starts(line, "X-ReAwakening-"));
        bool blank_end = in_main && !line[0];  // (blank lines in the main group: one goes after ours)
        if (ok && !drop && !blank_end) ok = buf_str(&b, line) && buf_chr(&b, '\n');
        line = next;
    }
    if (ok && in_main && !added)
        ok = buf_str(&b, "Exec=") && add_exec(&b, ai) && buf_str(&b, "\nTryExec=") && add_string(&b, ai) &&
             buf_str(&b, "\nStartupWMClass=lasrecomp\n" MARK "\n");
    free(in);
    if (!ok) { free(b.s); return NULL; }
    return b.s;
}

static bool ours(const char *text) {
    return text && (!strncmp(text, MARK "\n", strlen(MARK) + 1) || strstr(text, "\n" MARK "\n") ||
                    (strlen(text) >= strlen(MARK) + 1 && !strcmp(text + strlen(text) - strlen(MARK) - 1, "\n" MARK)));
}

// Another .desktop file in the applications folder that runs this AppImage (Gear Lever, AppImageLauncher, appimaged,
// one the player wrote): it's in the menu already
static bool other_entry_runs(const char *apps, const char *ai) {
    DIR *d = opendir(apps);
    if (!d) return false;
    bool found = false;
    struct dirent *e;
    while (!found && (e = readdir(d))) {
        size_t n = strlen(e->d_name);
        if (n < 9 || strcmp(e->d_name + n - 8, ".desktop") || !strcmp(e->d_name, "lasrecomp.desktop")) continue;
        char p[PATH_MAX];
        if (snprintf(p, sizeof p, "%s/%s", apps, e->d_name) >= (int)sizeof p) continue;
        char *t = read_file(p, 256 * 1024, NULL);
        if (!t) continue;
        for (char *line = t; line && *line && !found; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL)
            if (starts(line, "Exec=")) {
                char *v = strstr(line, ai);
                char *end = strchr(line, '\n');
                found = v && (!end || v < end);
            }
        free(t);
    }
    closedir(d);
    return found;
}

int desktop_entry_state(void) {
    const char *ai, *dir;
    char entry[PATH_MAX], apps[PATH_MAX];
    if (!appimage(&ai, &dir) || !in_data_home(ENTRY_REL, entry, sizeof entry) ||
        !in_data_home("applications", apps, sizeof apps))
        return DESKTOP_NONE;
    char icon[PATH_MAX];
    snprintf(icon, sizeof icon, "%s/usr/bin/icon.svg", dir);
    if (access(icon, R_OK) != 0) return DESKTOP_NONE;  // (an AppImage from before this: nothing to install from)
    char *t = read_file(entry, 256 * 1024, NULL);
    if (t || access(entry, F_OK) == 0) {
        bool mine = ours(t);
        free(t);
        return mine ? DESKTOP_OURS : DESKTOP_OTHER;
    }
    return other_entry_runs(apps, ai) ? DESKTOP_OTHER : DESKTOP_ABSENT;
}

// (icon caches: GTK ignores ~/.local/share/icons/hicolor/icon-theme.cache once the folder is newer than it)
static void touch_icon_dir(void) {
    char d[PATH_MAX];
    if (in_data_home(ICON_DIR_REL, d, sizeof d)) utime(d, NULL);
}

// writes what differs from this AppImage's entry and icon; *changed: something was written
static bool write_entry(bool *changed) {
    const char *ai, *dir;
    char entry[PATH_MAX], icon[PATH_MAX], src[PATH_MAX];
    *changed = false;
    if (!appimage(&ai, &dir) || !in_data_home(ENTRY_REL, entry, sizeof entry) || !in_data_home(ICON_REL, icon, sizeof icon))
        return false;
    snprintf(src, sizeof src, "%s/usr/bin/icon.svg", dir);
    size_t svg_n = 0, old_n = 0;
    char *svg = read_file(src, 4 * 1024 * 1024, &svg_n), *text = entry_text(ai, dir);
    bool ok = svg && text;
    if (ok) {  // the icon first: an entry is never there without it
        char *old = read_file(icon, 4 * 1024 * 1024, &old_n);
        if (!old || old_n != svg_n || memcmp(old, svg, svg_n)) {
            ok = write_file(icon, svg, svg_n);
            if (ok) *changed = true, touch_icon_dir();
        }
        free(old);
    }
    if (ok) {
        char *old = read_file(entry, 256 * 1024, NULL);
        if (!old || strcmp(old, text)) {
            ok = write_file(entry, text, strlen(text));
            if (ok) *changed = true;
        }
        free(old);
    }
    if (!ok) fprintf(stderr, "[desktop] can't write the app menu entry: %s\n", svg && text ? strerror(errno) : "not in the AppImage");
    free(svg), free(text);
    return ok;
}

bool desktop_entry_add(void) {
    int st = desktop_entry_state();
    if (st != DESKTOP_ABSENT && st != DESKTOP_OURS) return false;
    bool changed;
    bool ok = write_entry(&changed);
    if (ok) fprintf(stderr, "[desktop] added to the app menu\n");
    return ok;
}

bool desktop_entry_remove(void) {
    char entry[PATH_MAX], icon[PATH_MAX];
    if (!in_data_home(ENTRY_REL, entry, sizeof entry) || !in_data_home(ICON_REL, icon, sizeof icon)) return false;
    char *t = read_file(entry, 256 * 1024, NULL);
    bool mine = ours(t);
    free(t);
    if (!mine) return access(entry, F_OK) != 0;  // (not ours: left alone)
    if (unlink(entry) != 0 && errno != ENOENT) {
        fprintf(stderr, "[desktop] can't remove the app menu entry: %s\n", strerror(errno));
        return false;
    }
    if (unlink(icon) == 0) touch_icon_dir();
    fprintf(stderr, "[desktop] removed from the app menu\n");
    return true;
}

void desktop_entry_refresh(void) {
    if (desktop_entry_state() != DESKTOP_OURS) return;
    bool changed;
    if (write_entry(&changed) && changed) fprintf(stderr, "[desktop] app menu entry updated for this AppImage\n");
}

#else  // (not Linux: no AppImage)
int desktop_entry_state(void) { return DESKTOP_NONE; }
bool desktop_entry_add(void) { return false; }
bool desktop_entry_remove(void) { return false; }
void desktop_entry_refresh(void) {}
#endif
