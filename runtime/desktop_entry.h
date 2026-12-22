// Linux AppImage: ReAwakening in the desktop's app menu (#457), as AppImage integration tools do it. runtime/desktop_entry.c.
// Writes only under $XDG_DATA_HOME (default ~/.local/share), nothing else:
//   applications/lasrecomp.desktop                  the AppImage's own lasrecomp.desktop, Exec / TryExec its absolute path
//   icons/hicolor/scalable/apps/lasrecomp.svg      the icon (the AppImage's usr/bin/icon.svg)
// (lasrecomp: SDL's app id, the binary's name, so the taskbar matches the window to the entry.) The entry carries
// X-ReAwakening-AppImage=1: only an entry with it is ever changed or removed.
// Only from a mounted AppImage ($APPIMAGE absolute, this binary inside $APPDIR's mount), not in portable mode (a
// "<file>.AppImage.home" folder next to it: $HOME is that folder then). Elsewhere (other platforms, a build from
// source, the tarball, Android) the state is DESKTOP_NONE and the rest does nothing.
// The start screen asks once (settings.desktop_asked), Settings > Prelaunch adds or removes it, and every start from
// the AppImage brings an entry of ours up to date (desktop_entry_refresh: the AppImage moved or was renamed, a new
// icon). The updater replaces the AppImage at the same path, so an update keeps the entry right by itself.
// LARECOMP_DESKTOP_TEST=1 (tools/test_desktop_entry.c): $APPIMAGE / $APPDIR as given, the mount check skipped.
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    DESKTOP_NONE,    // not a mounted AppImage (or portable mode, or no usable home): nothing to offer
    DESKTOP_ABSENT,  // can be added
    DESKTOP_OURS,    // our entry is there (maybe for another path: desktop_entry_refresh)
    DESKTOP_OTHER,   // in the menu already another way: an integration tool's entry runs this AppImage, or a
                     // lasrecomp.desktop that isn't ours. Left alone, nothing offered.
};
int desktop_entry_state(void);
// Writes the entry and the icon. false: it couldn't (logged).
bool desktop_entry_add(void);
// Removes our entry and icon (an entry without our mark stays). false: it couldn't (logged).
bool desktop_entry_remove(void);
// Our entry there: rewrites it and the icon when they differ from this AppImage's (moved, renamed, new icon).
void desktop_entry_refresh(void);

#ifdef __cplusplus
}
#endif
