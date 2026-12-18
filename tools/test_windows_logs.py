"""Independent Windows logs, latest-run alias, bounded backups and inherited relaunches."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

if os.name != 'nt':
    raise SystemExit('This regression requires Windows')
root = Path(__file__).resolve().parents[1]
source = (root/'runtime/platform/windows.c').read_text()
logging = source[source.index('static char g_log_path[MAX_PATH]'):source.index('// The recompiled game code')]
harness = r'''
#include <windows.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <io.h>
#include <fcntl.h>
#include <stdint.h>
static BOOL hard_link(const char *link, const char *source, LPSECURITY_ATTRIBUTES security) {
    if (getenv("TEST_NO_HARDLINK")) { SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
    return CreateHardLinkA(link, source, security);
}
#define CreateHardLinkA hard_link
// ReFS: replacing lasrecomp.log while it links to an open session log fails. TEST_RENAME_LOCKED also refuses the
// POSIX-semantics rename, leaving only the copy on exit.
static BOOL move_file(const char *from, const char *to, DWORD flags) {
    if (getenv("TEST_ALIAS_LOCKED") && (flags & MOVEFILE_REPLACE_EXISTING)) { SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    return MoveFileExA(from, to, flags);
}
#define MoveFileExA move_file
static BOOL set_info(HANDLE file, FILE_INFO_BY_HANDLE_CLASS type, void *info, DWORD size) {
    if (getenv("TEST_RENAME_LOCKED") && type == (FILE_INFO_BY_HANDLE_CLASS)22) { SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    return SetFileInformationByHandle(file, type, info, size);
}
#define SetFileInformationByHandle set_info
static HANDLE create_file(const char *path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES security,
                          DWORD disposition, DWORD flags, HANDLE template) {
    bool collision = disposition == CREATE_NEW && getenv("TEST_LOG_TIME_COLLISION");
    HANDLE file = CreateFileA(path, access | (collision ? FILE_WRITE_ATTRIBUTES : 0), share, security, disposition, flags, template);
    if (file != INVALID_HANDLE_VALUE && collision) {
        FILETIME same = {.dwLowDateTime = 1, .dwHighDateTime = 1};
        if (!SetFileTime(file, &same, NULL, NULL)) exit(11);
    }
    return file;
}
#define CreateFileA create_file
''' + logging + r'''
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    bool console = !strcmp(argv[1], "console");
    bool handoff = !strcmp(argv[1], "handoff");
    bool launcher = !strncmp(argv[1], "launcher", 8);  // (RecompLauncher: stderr is its pipe)
    // Model a GUI launch without a console while keeping the test runner's own handles untouched.
    if (!console && !launcher && strcmp(argv[1], "child-inherited")) SetStdHandle(STD_ERROR_HANDLE, NULL);
    log_to_file_without_console();
    if (!strcmp(argv[1], "reject")) return g_log_path[0] ? 3 : 0;
    if (console ? g_log_path[0] != 0 : g_log_path[0] == 0) return 4;
    if (fprintf(stdout, "stdout:%s\n", argv[1]) < 0 || fflush(stdout)) return 9;
    if (fprintf(stderr, "stderr:%s\n", argv[1]) < 0 || fflush(stderr)) return 10;
    if (!strcmp(argv[1], "parent") || !strcmp(argv[1], "launcher-parent") || handoff) {
        char exe[MAX_PATH], command[MAX_PATH + 32];
        if (!GetModuleFileNameA(NULL, exe, sizeof exe)) return 5;
        snprintf(command, sizeof command, "\"%s\" %s", exe, handoff ? "child-inherited" : "child");
        STARTUPINFOA startup = {.cb = sizeof startup};
        if (handoff) {
            startup.dwFlags = STARTF_USESTDHANDLES;
            startup.hStdOutput = (HANDLE)_get_osfhandle(_fileno(stdout));
            startup.hStdError = (HANDLE)_get_osfhandle(_fileno(stderr));
            SetHandleInformation(startup.hStdOutput, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
            SetHandleInformation(startup.hStdError, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
        }
        PROCESS_INFORMATION child = {0};
        if (!CreateProcessA(NULL, command, NULL, NULL, handoff, CREATE_NO_WINDOW, NULL, NULL, &startup, &child)) return 6;
        DWORD waited = WaitForSingleObject(child.hProcess, 10000), status = 7;
        if (waited == WAIT_TIMEOUT) TerminateProcess(child.hProcess, 8);
        GetExitCodeProcess(child.hProcess, &status);
        CloseHandle(child.hThread); CloseHandle(child.hProcess);
        if (waited != WAIT_OBJECT_0 || status) return 7;
        if (handoff) ExitProcess(0);  // Relaunch bypasses the parent's atexit publisher.
        fprintf(stderr, "parent-after-child\n");
    } else if (!strncmp(argv[1], "independent", 11)) Sleep(500);
    else if (!strcmp(argv[1], "hold")) {
        char ready[MAX_PATH], done[MAX_PATH];
        snprintf(ready, sizeof ready, "%s.ready", g_log_path);
        snprintf(done, sizeof done, "%s.done", g_log_path);
        FILE *f = fopen(ready, "wb"); if (!f) return 8; fclose(f);
        for (int i=0; i<1000 && GetFileAttributesA(done)==INVALID_FILE_ATTRIBUTES; i++) Sleep(20);
        fprintf(stderr, "hold-finished\n");
    }
    return 0;
}
'''
# LOG_TEST_DIR: where the test makes its folder (default build/). CI points it at C: (NTFS): on a ReFS drive the
# latest-run alias can't move while an older run still has its log open (a known gap in the log code).
build = Path(os.environ.get('LOG_TEST_DIR') or root/'build').resolve()
build.mkdir(exist_ok=True)
import ctypes
fs = ctypes.create_unicode_buffer(32)
ctypes.windll.kernel32.GetVolumeInformationW(build.anchor, None, 0, None, None, None, fs, 32)
print(f'Log test folder: {build} ({fs.value or "unknown filesystem"})')
with tempfile.TemporaryDirectory(prefix='windows-logs-', dir=build) as directory:
    temporary = Path(directory).resolve()
    assert temporary.is_relative_to(build)
    cfile = temporary/'logs.c'; cfile.write_text(harness)
    exe = temporary/'logs.exe'
    subprocess.run(shlex.split(os.environ.get('CC', 'clang')) + ['-std=gnu11', '-O1', str(cfile),
                   '-Wl,--subsystem,windows', '-o', str(exe)], check=True)
    env = {k:v for k,v in os.environ.items() if k.upper() not in ('LASRECOMP_LOG_FILE', 'LASRECOMP_LOG_APPEND')}

    def start(label, environment=env):
        return subprocess.Popen([str(exe), label], env=environment, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                creationflags=subprocess.CREATE_NO_WINDOW)

    def finish(process):
        try:
            out, err = process.communicate(timeout=15)
        except subprocess.TimeoutExpired:
            process.kill(); process.wait(); raise
        assert process.returncode == 0, (process.returncode, out, err)
        return out, err

    def session_lines(log):
        lines = log.read_text().splitlines()
        assert lines and lines[0] == f'[session] {log.name}', (log.name, lines)
        return [line for line in lines[1:] if not line.startswith('[log] ')]  # (notes from the log code itself)

    def stale(log):  # (the alias couldn't be pointed at this run: some ReFS volumes refuse both renames)
        return b'[log] lasrecomp.log still names an older run' in log.read_bytes()

    # Filesystems and Windows timer resolutions can give simultaneous runs the
    # same creation time. Neither run may publish over the other one's log.
    processes = [start(f'independent-{i}', env | {'TEST_LOG_TIME_COLLISION':'1'}) for i in range(2)]
    try:
        for process in processes: finish(process)
    finally:
        for process in processes:
            if process.poll() is None: process.kill(); process.wait()
    for i, process in enumerate(processes):
        log, = temporary.glob(f'lasrecomp-backup-*-{process.pid}.log')
        assert log.exists(), 'Independent GUI launches did not get separate logs'
        lines = session_lines(log)
        assert lines == [f'stdout:independent-{i}', f'stderr:independent-{i}'], (log.name, lines)

    parent = start('parent'); finish(parent)
    parent_log, = temporary.glob(f'lasrecomp-backup-*-{parent.pid}.log')
    lines = session_lines(parent_log)
    assert lines == ['stdout:parent', 'stderr:parent', 'stdout:child', 'stderr:child', 'parent-after-child'], lines
    assert len(list(temporary.glob('lasrecomp-*.log'))) == 3, 'Relaunch created another log'
    assert (temporary/'lasrecomp.log').read_bytes() == parent_log.read_bytes()
    assert finish(start('console')) == (b'stdout:console\r\n', b'stderr:console\r\n')
    finish(start('reject', env | {'LASRECOMP_LOG_FILE': 'x'*300}))
    finish(start('reject', env | {'LASRECOMP_LOG_FILE': str(temporary/'missing/log.txt')}))
    assert len(list(temporary.glob('*.log'))) == 4

    # A real GUI launch has invalid CRT descriptors as well as no Win32 standard
    # handles. Merely SetStdHandle(NULL) in the piped cases above doesn't model it.
    startup = subprocess.STARTUPINFO()
    startup.dwFlags = subprocess.STARTF_USESTDHANDLES | subprocess.STARTF_USESHOWWINDOW
    startup.hStdInput = startup.hStdOutput = startup.hStdError = 0
    startup.wShowWindow = subprocess.SW_HIDE
    bare = subprocess.Popen([str(exe), 'bare-gui'], env=env, startupinfo=startup,
                            creationflags=subprocess.CREATE_NO_WINDOW)
    finish(bare)
    bare_log, = temporary.glob(f'lasrecomp-backup-*-{bare.pid}.log')
    lines = session_lines(bare_log)
    assert lines == ['stdout:bare-gui', 'stderr:bare-gui'], (bare_log.name, lines)
    assert (temporary/'lasrecomp.log').read_bytes() == bare_log.read_bytes()

    # The alias is live while the newest session runs; pruning leaves older active
    # sessions alone, and an older exit must never replace the newest report.
    import time
    def held(environment=env):
        process = start('hold', environment)
        for _ in range(250):
            ready = list(temporary.glob(f'lasrecomp-backup-*-{process.pid}.log.ready'))
            if ready:
                return process, Path(str(ready[0])[:-6])
            assert process.poll() is None
            time.sleep(.02)
        raise AssertionError('Held process did not become ready')
    def release(process, path):
        Path(str(path)+'.done').touch()
        finish(process)

    def listing():  # (printed when a rotation fails: which names exist, which session each holds, the [log] lines)
        for f in sorted(temporary.iterdir()):
            if f.suffix not in ('.log', '.tmp'): continue
            lines = f.read_bytes().splitlines()
            notes = [l for l in lines if l.startswith(b'[log]')]
            print(f'{f.name}: {f.stat().st_size} bytes, links {os.stat(f).st_nlink}, created {getattr(f.stat(), 'st_birthtime_ns', f.stat().st_ctime_ns)},'
                  f' first {lines[:1]}, last {lines[-1:]}, {notes}')

    def rotation(environment):
        try: rotation_steps(environment)
        except AssertionError:
            print('rotation failed under', {k: v for k, v in environment.items() if k.startswith('TEST_')}); listing()
            raise

    def rotation_steps(environment):
        live, live_log = held(environment)
        try:
            if not stale(live_log): assert (temporary/'lasrecomp.log').read_bytes() == live_log.read_bytes()
            for i in range(8):
                newest = start(f'rotation-{i}', environment); finish(newest)
            assert live_log.exists(), 'Pruning removed a running session'
            latest = (temporary/'lasrecomp.log').read_bytes()
            assert b'rotation-7' in latest
            release(live, live_log)
            assert (temporary/'lasrecomp.log').read_bytes() == latest, 'Older exit replaced the latest run'
            finish(start('prune-completed', environment))
            assert len(list(temporary.glob('lasrecomp-backup-*.log'))) == 5
            assert not live_log.exists()
            for log in temporary.glob('lasrecomp-backup-*.log'): session_lines(log)  # (none written through the alias)
            assert not list(temporary.glob('*.tmp'))
        finally:
            if live.poll() is None: release(live, live_log)

    rotation(env)
    # Some ReFS volumes refuse MoveFileEx's replace while the alias links to an open log (error 5): the POSIX rename
    # keeps it live. Where that is refused too (error 50 on a GitHub runner's D:), the newest run copies its log there
    # on exit, and older exits still leave it alone.
    locked_env = env | {'TEST_ALIAS_LOCKED':'1'}
    rotation(locked_env)
    stale_env = locked_env | {'TEST_RENAME_LOCKED':'1'}
    rotation(stale_env)
    # (with an old creation time, as NTFS name tunneling can give it: launch order is the stamp in the name)
    handoff = start('handoff', stale_env | {'TEST_LOG_TIME_COLLISION':'1'}); finish(handoff)
    handoff_log, = temporary.glob(f'lasrecomp-backup-*-{handoff.pid}.log')
    if (temporary/'lasrecomp.log').read_bytes() != handoff_log.read_bytes():
        listing(); raise AssertionError('Relaunched game left the alias stale')

    # FAT/exFAT fallback copies on exit and still chooses by launch order.
    fallback_env = env | {'TEST_NO_HARDLINK':'1', 'TEST_LOG_TIME_COLLISION':'1'}
    old, old_log = held(fallback_env)
    try:
        finish(start('fallback-newest', fallback_env))
        latest = (temporary/'lasrecomp.log').read_bytes()
        assert b'fallback-newest' in latest
        release(old, old_log)
        assert (temporary/'lasrecomp.log').read_bytes() == latest
    finally:
        if old.poll() is None: release(old, old_log)
    # The relaunched game inherits valid handles and must publish on its own;
    # the launcher exits through ExitProcess, without invoking atexit.
    handoff = start('handoff', fallback_env); finish(handoff)
    handoff_log, = temporary.glob(f'lasrecomp-backup-*-{handoff.pid}.log')
    assert session_lines(handoff_log) == ['stdout:handoff', 'stderr:handoff', 'stdout:child-inherited', 'stderr:child-inherited']
    assert (temporary/'lasrecomp.log').read_bytes() == handoff_log.read_bytes()
    # Only lasrecomp-backup-*.log files are pruned; other logs (another tool's, unrelated names) are left alone.
    others=[temporary/f'lasrecomp-{100+i}.log' for i in range(3)] + [temporary/'lasrecomp-custom.log']
    for other in others: other.write_text('keep me')
    finish(start('after-others'))
    assert len(list(temporary.glob('lasrecomp-backup-*.log'))) == 5
    assert all(other.read_text() == 'keep me' for other in others)
    # RecompLauncher keeps stderr (a pipe) as its game output: the log is written all the same, and the launcher's
    # stream gets every line of it, a relaunched game's included. Other pipes keep the old behaviour (no log).
    launcher_env = env | {'RECOMPLAUNCHER': '1'}
    for label, expected in (('launcher', ['stdout:launcher', 'stderr:launcher']),
                            ('launcher-parent', ['stdout:launcher-parent', 'stderr:launcher-parent', 'stdout:child',
                                                 'stderr:child', 'parent-after-child'])):
        process = start(label, launcher_env)
        out, err = finish(process)
        log, = temporary.glob(f'lasrecomp-backup-*-{process.pid}.log')
        assert session_lines(log) == expected, (label, log.read_text())
        assert out == b'' and err == log.read_bytes(), (label, out, err, log.read_bytes())
    before = set(temporary.glob('*.log'))
    assert finish(start('console', env | {'RECOMPLAUNCHER': '0'})) == (b'stdout:console\r\n', b'stderr:console\r\n')
    assert set(temporary.glob('*.log')) == before
print('PASS: RecompLauncher log and stream, independent/relaunched writers, live latest log, five backups, active-session protection, exit ordering, ReFS alias replace and stale copy, fallback, other logs untouched')
