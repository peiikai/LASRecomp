// The game's own save mount (runtime/services/fs.c, as tools/test_host_fs.h runs it) for tools/test_saves.c, so a
// cut-off import is made whole by the real mount (saves_finish_dir, then recover_save_flags and the dropped working
// copies), not by a copy of it in the test.
#define HOST_FS_REAL_SAVES
#include "test_host_fs.h"

// Mount save_dir/save_0 as the game does at the start of a run, and close it again
void test_saves_mount(const char *save_dir) {
    setenv("LARECOMP_SAVE_DIR", save_dir, 1);
    Service *m = open_host_fs("save_0");
    assert(m);
    m->on_close(m);
    free(m->state);
    free(m);
    mounts_reset();  // (as a new run: no live mounts)
    unsetenv("LARECOMP_SAVE_DIR");
}
