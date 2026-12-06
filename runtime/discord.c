// Discord Rich Presence (Interface > Enable Discord Rich Presence, on by default; user 2026-12-06). Shows
// "Playing ReAwakening" with the time since launch, and in game whether a randomizer seed is on. No Discord SDK: the
// Discord app's local IPC (a unix socket discord-ipc-N in $XDG_RUNTIME_DIR / $TMPDIR / /tmp, a named pipe
// \\.\pipe\discord-ipc-N on Windows), framed as [u32 opcode][u32 length][JSON], little endian:
//   handshake {"v":1,"client_id":...} -> Discord answers DISPATCH READY -> SET_ACTIVITY frames (activity null clears).
// Adapted from borealis::discord (encounter/borealis, MIT, Copyright 2026 Luke Street: licenses/borealis-MIT.txt),
// as Dusklight (TwilitRealm/dusklight, CC0) uses it.
//
// Its own thread, like the LiveSplit client: the game and the start screen never wait on it. While Discord isn't
// running it tries again quietly (2 s, doubling up to 30 s) with one log line. Turning the setting off clears the
// presence at once and closes the connection; on again connects again. A sandbox that can't reach the socket
// (Flatpak / RecompLauncher) never connects: nothing happens. Android / iOS: not built.
#include "discord.h"
#include "platform.h"

#if defined(__ANDROID__) || PLAT_IOS
void discord_poke(void) {}
void discord_set_scene(int scene) { (void)scene; }
#else

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN  // (the Windows build passes it too)
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../third_party/yyjson/yyjson.h"
#include "rt.h"
#include "settings.h"

// The ReAwakening application in Discord's Developer Portal (public: Discord shows it to anyone). Its Rich Presence
// art asset "icon" is ReAwakening's own icon (docs/icon/icon_1024.png).
#define APP_ID "1579209810396577909"
#define LARGE_IMAGE "icon"
#define LARGE_TEXT "ReAwakening"

enum { OP_HANDSHAKE = 0, OP_FRAME = 1, OP_CLOSE = 2, OP_PING = 3, OP_PONG = 4 };
enum { MAX_PAYLOAD = 64 * 1024, RETRY_FIRST_S = 2, RETRY_MAX_S = 30 };

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond = PTHREAD_COND_INITIALIZER;
static int g_started;
static int g_scene = DISCORD_START_SCREEN;
static int g_wake;        // poked: try to connect now (the setting came on)
static int64_t g_launch;  // the presence's start time (seconds since 1970): the app's launch

// ---- the connection

typedef struct {
#ifdef _WIN32
    HANDLE h;
#else
    int fd;
#endif
    uint8_t *in;  // bytes read, not yet a whole frame
    size_t in_n, in_cap;
} Conn;

static bool conn_is_open(const Conn *c) {
#ifdef _WIN32
    return c->h != INVALID_HANDLE_VALUE;
#else
    return c->fd >= 0;
#endif
}

static void conn_close(Conn *c) {
#ifdef _WIN32
    if (c->h != INVALID_HANDLE_VALUE) CloseHandle(c->h);
    c->h = INVALID_HANDLE_VALUE;
#else
    if (c->fd >= 0) close(c->fd);
    c->fd = -1;
#endif
    c->in_n = 0;
}

#ifndef _WIN32
static bool try_socket(Conn *c, const char *dir, const char *sub, int n) {
    struct sockaddr_un a;
    memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    int len = snprintf(a.sun_path, sizeof a.sun_path, "%s%s/discord-ipc-%d", dir, sub, n);
    if (len <= 0 || len >= (int)sizeof a.sun_path) return false;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return false;
    if (connect(fd, (struct sockaddr *)&a, sizeof a) != 0) {
        if (n == 0 && getenv("LARECOMP_DISCORD_TRACE")) LOG("[discord] %s: %s\n", a.sun_path, strerror(errno));
        close(fd);
        return false;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    c->fd = fd;
    return true;
}
#endif

static bool conn_open(Conn *c) {
#ifdef _WIN32
    for (int n = 0; n < 10; n++) {
        char name[32];
        snprintf(name, sizeof name, "\\\\.\\pipe\\discord-ipc-%d", n);
        HANDLE h = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY && WaitNamedPipeA(name, 200))
            h = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            c->h = h;
            return true;
        }
    }
    return false;
#else
    // the usual temp folders, and in each the Flatpak / Snap Discord's sub-folders (a Discord installed that way
    // puts its socket there; the game outside a sandbox can still reach it)
    const char *envs[] = {"XDG_RUNTIME_DIR", "TMPDIR", "TMP", "TEMP"};
    const char *dirs[5];
    int nd = 0;
    for (int i = 0; i < 4; i++) {
        const char *v = getenv(envs[i]);
        if (!v || !*v) continue;
        bool dup = false;
        for (int j = 0; j < nd; j++) dup |= !strcmp(dirs[j], v);
        if (!dup) dirs[nd++] = v;
    }
    bool have_tmp = false;
    for (int j = 0; j < nd; j++) have_tmp |= !strcmp(dirs[j], "/tmp");
    if (!have_tmp) dirs[nd++] = "/tmp";
    static const char *subs[] = {"", "/app/com.discordapp.Discord", "/snap.discord"};
    for (int d = 0; d < nd; d++)
        for (int s = 0; s < 3; s++)
            for (int n = 0; n < 10; n++)
                if (try_socket(c, dirs[d], subs[s], n)) return true;
    return false;
#endif
}

static bool conn_write(Conn *c, uint32_t op, const char *json) {
    size_t len = strlen(json);
    if (!conn_is_open(c) || len > MAX_PAYLOAD) return false;
    uint8_t *buf = malloc(8 + len);
    if (!buf) return false;
    for (int i = 0; i < 4; i++) buf[i] = (uint8_t)(op >> (8 * i)), buf[4 + i] = (uint8_t)((uint32_t)len >> (8 * i));
    memcpy(buf + 8, json, len);
    size_t done = 0, total = 8 + len;
    bool ok = true;
    while (done < total) {
#ifdef _WIN32
        DWORD w = 0;
        if (!WriteFile(c->h, buf + done, (DWORD)(total - done), &w, NULL) || !w) { ok = false; break; }
        done += w;
#else
#ifdef MSG_NOSIGNAL
        ssize_t w = send(c->fd, buf + done, total - done, MSG_NOSIGNAL);
#else
        ssize_t w = send(c->fd, buf + done, total - done, 0);
#endif
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct timespec ts = {0, 1000000};
            nanosleep(&ts, NULL);
            continue;
        }
        if (w <= 0) { ok = false; break; }
        done += (size_t)w;
#endif
    }
    free(buf);
    if (!ok) conn_close(c);
    return ok;
}

// Reads what's there without waiting. Returns 1 with a whole frame (*json malloc'd), 0 for none yet, -1: closed / bad.
static int conn_read(Conn *c, uint32_t *op, char **json) {
    for (;;) {
        uint8_t tmp[4096];
        long got;
#ifdef _WIN32
        DWORD avail = 0, r = 0;
        if (!PeekNamedPipe(c->h, NULL, 0, NULL, &avail, NULL)) return conn_close(c), -1;
        if (!avail) break;
        if (!ReadFile(c->h, tmp, avail < sizeof tmp ? avail : (DWORD)sizeof tmp, &r, NULL) || !r)
            return conn_close(c), -1;
        got = (long)r;
#else
        ssize_t r = recv(c->fd, tmp, sizeof tmp, 0);
        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (r <= 0) return conn_close(c), -1;
        got = (long)r;
#endif
        if (c->in_n + (size_t)got > c->in_cap) {
            size_t cap = c->in_cap ? c->in_cap * 2 : 8192;
            while (cap < c->in_n + (size_t)got) cap *= 2;
            uint8_t *p = realloc(c->in, cap);
            if (!p) return conn_close(c), -1;
            c->in = p, c->in_cap = cap;
        }
        memcpy(c->in + c->in_n, tmp, (size_t)got);
        c->in_n += (size_t)got;
    }
    if (c->in_n < 8) return 0;
    uint32_t o = 0, len = 0;
    for (int i = 0; i < 4; i++) o |= (uint32_t)c->in[i] << (8 * i), len |= (uint32_t)c->in[4 + i] << (8 * i);
    if (len > MAX_PAYLOAD) return conn_close(c), -1;
    if (c->in_n < 8 + (size_t)len) return 0;
    char *s = malloc(len + 1);
    if (!s) return conn_close(c), -1;
    memcpy(s, c->in + 8, len);
    s[len] = 0;
    memmove(c->in, c->in + 8 + len, c->in_n - 8 - len);
    c->in_n -= 8 + len;
    *op = o, *json = s;
    return 1;
}

static int my_pid(void) {
#ifdef _WIN32
    return (int)GetCurrentProcessId();
#else
    return (int)getpid();
#endif
}

// SET_ACTIVITY for this scene; scene < 0: none (clears it)
static void activity_json(char *out, size_t cap, int scene, unsigned nonce) {
    if (scene < 0) {
        snprintf(out, cap, "{\"cmd\":\"SET_ACTIVITY\",\"nonce\":\"%u\",\"args\":{\"pid\":%d,\"activity\":null}}", nonce,
                 my_pid());
        return;
    }
    char details[64] = "";
    if (scene == DISCORD_VANILLA) snprintf(details, sizeof details, "\"details\":\"Vanilla\",");
    if (scene == DISCORD_RANDO) snprintf(details, sizeof details, "\"details\":\"Randomizer\",");
    snprintf(out, cap,
             "{\"cmd\":\"SET_ACTIVITY\",\"nonce\":\"%u\",\"args\":{\"pid\":%d,\"activity\":{%s"
             "\"timestamps\":{\"start\":%lld},\"assets\":{\"large_image\":\"" LARGE_IMAGE "\",\"large_text\":\"" LARGE_TEXT
             "\"}}}}",
             nonce, my_pid(), details, (long long)g_launch);
}

// "cmd" and "evt" of a JSON frame (empty when missing)
static void frame_kind(const char *json, char *cmd, char *evt, size_t cap) {
    cmd[0] = evt[0] = 0;
    yyjson_doc *d = yyjson_read(json, strlen(json), 0);
    if (!d) return;
    yyjson_val *root = yyjson_doc_get_root(d);
    const char *c = yyjson_get_str(yyjson_obj_get(root, "cmd")), *e = yyjson_get_str(yyjson_obj_get(root, "evt"));
    if (c) snprintf(cmd, cap, "%s", c);
    if (e) snprintf(evt, cap, "%s", e);
    yyjson_doc_free(d);
}

static void wait_ms(int ms) {  // (g_lock held)
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (long)(ms % 1000) * 1000000;
    if (ts.tv_nsec >= 1000000000) ts.tv_sec++, ts.tv_nsec -= 1000000000;
    pthread_cond_timedwait(&g_cond, &g_lock, &ts);
}

static bool wanted(void) { return g_settings.discord_presence && !getenv("LARECOMP_NO_DISCORD"); }

static void *thread_main(void *arg) {
    (void)arg;
    Conn c;
    memset(&c, 0, sizeof c);
#ifdef _WIN32
    c.h = INVALID_HANDLE_VALUE;
#else
    c.fd = -1;
#endif
    bool ready = false, told_waiting = false;
    int sent = -2;  // the scene Discord shows (-1: cleared, -2: unknown / not connected)
    int retry_s = RETRY_FIRST_S;
    time_t next_try = 0;
    unsigned nonce = 1;
    char buf[1024];
    pthread_mutex_lock(&g_lock);
    for (;;) {
        bool want = wanted();
        int scene = g_scene;
        if (g_wake) g_wake = 0, next_try = 0, retry_s = RETRY_FIRST_S;
        pthread_mutex_unlock(&g_lock);

        if (!want && conn_is_open(&c)) {  // turned off: clear now, then let go of the connection
            if (ready && sent != -1) {
                activity_json(buf, sizeof buf, -1, nonce++);
                conn_write(&c, OP_FRAME, buf);
            }
            conn_close(&c);
            ready = false, sent = -2;
            LOG("[discord] presence off\n");
        }
        if (want && !conn_is_open(&c) && time(NULL) >= next_try) {
            if (conn_open(&c)) {
                snprintf(buf, sizeof buf, "{\"v\":1,\"client_id\":\"" APP_ID "\"}");
                if (!conn_write(&c, OP_HANDSHAKE, buf)) conn_close(&c);
            }
            if (!conn_is_open(&c)) {
                if (!told_waiting) LOG("[discord] Discord isn't running (or can't be reached): trying again quietly\n");
                told_waiting = true;
                next_try = time(NULL) + retry_s;
                retry_s = retry_s * 2 > RETRY_MAX_S ? RETRY_MAX_S : retry_s * 2;
            }
        }
        while (conn_is_open(&c)) {  // what Discord sent
            uint32_t op;
            char *json = NULL;
            int r = conn_read(&c, &op, &json);
            if (r <= 0) break;
            if (getenv("LARECOMP_DISCORD_TRACE")) LOG("[discord] < %u %.400s\n", op, json);  // (test: what Discord says)
            if (op == OP_PING) conn_write(&c, OP_PONG, json);
            else if (op == OP_CLOSE) {
                LOG("[discord] Discord closed the connection: %.200s\n", json);
                conn_close(&c);
            } else if (op == OP_FRAME) {
                char cmd[32], evt[32];
                frame_kind(json, cmd, evt, sizeof cmd);
                if (!ready && !strcmp(cmd, "DISPATCH") && !strcmp(evt, "READY")) {
                    ready = true, sent = -2, told_waiting = false, retry_s = RETRY_FIRST_S;
                    LOG("[discord] connected\n");
                } else if (!strcmp(evt, "ERROR")) {
                    LOG("[discord] error: %.200s\n", json);
                }
            }
            free(json);
        }
        if (!conn_is_open(&c) && (ready || sent != -2)) {  // (lost it: Discord quit)
            if (ready) LOG("[discord] disconnected\n");
            ready = false, sent = -2;
            next_try = time(NULL) + retry_s;
        }
        if (ready && want && sent != scene) {
            activity_json(buf, sizeof buf, scene, nonce++);
            if (conn_write(&c, OP_FRAME, buf)) sent = scene;
        }

        pthread_mutex_lock(&g_lock);
        if (!wanted() && !conn_is_open(&c)) wait_ms(5000);  // (off: nothing to do till poked)
        else if (g_scene == sent || !ready) wait_ms(500);
    }
    return NULL;
}

void discord_poke(void) {
    { extern void settings_load(void); settings_load(); }  // (once; the start screen may come first)
    pthread_mutex_lock(&g_lock);
    if (!g_launch) g_launch = (int64_t)time(NULL);
    if (!g_started && wanted()) {
        g_started = 1;
        pthread_t t;
        if (pthread_create(&t, NULL, thread_main, NULL) == 0) pthread_detach(t);
        else LOG("[discord] cannot start its thread\n");
    }
    g_wake = 1;
    pthread_cond_signal(&g_cond);
    pthread_mutex_unlock(&g_lock);
}

void discord_set_scene(int scene) {
    pthread_mutex_lock(&g_lock);
    g_scene = scene;
    pthread_cond_signal(&g_cond);
    pthread_mutex_unlock(&g_lock);
}

#endif
