// The game-code builder's cache: receipts validate completed objects; an OS lock keeps builders apart.
// Generated source and logs survive interruption, but are removed after successful publication.
#include "build_cache.h"
#include "cache_sha256.h"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <chrono>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif
namespace fs = std::filesystem;
struct BuildCache {
    fs::path root;
    fs::path store;  // this build identity's folder of the shared object store (empty: no store)
#ifdef _WIN32
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~BuildCache() {
        if (handle != INVALID_HANDLE_VALUE)
            CloseHandle(handle);
    }
#else
    int handle = -1;
    ~BuildCache() {
        if (handle >= 0) {
            flock(handle, LOCK_UN);
            close(handle);
        }
    }
#endif
};
namespace {
std::string g_store;  // build_cache_set_store
void need(bool ok, const char *why) {
    if (!ok)
        throw std::runtime_error(why);
}
void error(char *out, size_t cap, const std::exception &e) {
    if (cap)
        snprintf(out, cap, "%s", e.what());
}
bool is_link(const fs::path &p) {
#ifdef _WIN32
    // Cloud placeholders also have REPARSE_POINT: only symlinks and junctions redirect the path.
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW(p.c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) return false;
    FindClose(find);
    return (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
           (data.dwReserved0 == IO_REPARSE_TAG_SYMLINK || data.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT);
#else
    return fs::is_symlink(fs::symlink_status(p));
#endif
}
void plain(const fs::path &p) {
    fs::path part;
    bool inside = false;
    for (const auto &c : fs::absolute(p)) {
        part /= c;
        if (c == ".gamebuild") inside = true;
        if (inside) need(!is_link(part), "The build cache cannot contain symlinks or junctions.");
    }
    if (!inside) need(!is_link(p), "Build files cannot be symlinks or junctions.");
}
void plain_tree(const fs::path &p) {
    plain(p);
    for (auto it = fs::recursive_directory_iterator(p); it != fs::recursive_directory_iterator(); ++it)
        need(it.depth() < 32 && !is_link(it->path()), "Unsafe build cache entry.");
}
std::string digest(const fs::path &p) {
    plain(p);
    need(fs::is_regular_file(p), "A build input is missing.");
    std::ifstream f(p, std::ios::binary);
    need(bool(f), "Cannot read a build input.");
    CacheSha256 hash;
    char block[65536];
    while (f.read(block, sizeof block) || f.gcount())
        hash.add(block, (size_t)f.gcount());
    need(f.eof(), "Cannot finish reading a build input.");
    return hash.finish();
}
std::string read(const fs::path &p, uintmax_t limit = 1 << 20) {
    plain(p);
    need(fs::file_size(p) <= limit, "Invalid build cache record.");
    std::ifstream f(p, std::ios::binary);
    need(bool(f), "Cannot read the build cache.");
    return {std::istreambuf_iterator<char>(f), {}};
}
void replace(const fs::path &from, const fs::path &to) {
    plain(from);
    plain(to);
#ifdef _WIN32
    need(MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0,
         "Cannot replace a build file.");
#else
    fs::rename(from, to);
#endif
}
void write(const fs::path &p, const std::string &data) {
    plain(p);
    auto tmp = p;
    tmp += ".writing";
    plain(tmp);
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    f << data;
    f.close();
    need(bool(f), "Cannot write a build cache record.");
    replace(tmp, p);
}
bool valid_stem(const std::string &s) {
    return !s.empty() && s.size() < 64 &&
           s.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == std::string::npos;
}
// The shared object store (build_cache_set_store) is outside .gamebuild, so plain() would check only a path's last
// part: here no part from the store's folder down may be a link.
void plain_store(const fs::path &p) {
    fs::path root = fs::u8path(g_store), part = root;
    need(!is_link(root), "The object store cannot be a symlink or junction.");
    for (const auto &c : p.lexically_relative(root)) {
        need(c != "..", "Path outside the object store.");
        if (c == ".") continue;
        part /= c;
        need(!is_link(part), "The object store cannot contain symlinks or junctions.");
    }
}
// A hard link where the file system allows one (no second copy on disk), else a copy. Objects are only ever replaced
// by renaming a new file over them, never written in place, so the linked names never see each other's changes.
void link_or_copy(const fs::path &from, const fs::path &to) {
    std::error_code ec;
    fs::remove(to, ec);
    fs::create_hard_link(from, to, ec);
    if (ec) fs::copy_file(from, to, fs::copy_options::overwrite_existing);
}
void touch(const fs::path &p) {  // (the store's pruning keeps the most recently used objects)
    std::error_code ec;
    fs::last_write_time(p, fs::file_time_type::clock::now(), ec);
}
std::string object_receipt(const std::string &source_hash, const std::string &object_hash) {
    return "LASOBJ1\n" + source_hash + "\n" + object_hash + "\n";
}
// Keeps a completed object in the store. A store failure never fails the build: it only costs a later compile.
void store_put(BuildCache *c, const fs::path &obj, const std::string &source_hash, const std::string &object_hash) {
    if (c->store.empty()) return;
    try {
        auto o = c->store / (source_hash + ".o"), rec = c->store / (source_hash + ".receipt");
        plain_store(rec);
        plain_store(o);
        auto expected = object_receipt(source_hash, object_hash);
        if (fs::exists(o) && fs::exists(rec) && read(rec, 256) == expected) {
            touch(o);
            return;
        }
        fs::create_directories(c->store);
        auto tmp = c->store / (source_hash + ".o." + std::to_string((long long)
#ifdef _WIN32
                                                                    GetCurrentProcessId()
#else
                                                                    getpid()
#endif
                                                                    ) + ".tmp");
        plain_store(tmp);
        link_or_copy(obj, tmp);
        replace(tmp, o);
        write(rec, expected);
    } catch (const std::exception &e) {
        fprintf(stderr, "[gamebuild] object store: %s\n", e.what());
    }
}
// The store's object for this source as <stem>.o with its receipt; false when it has none (or a damaged one).
bool store_get(BuildCache *c, const std::string &stem, const std::string &source_hash) {
    if (c->store.empty()) return false;
    auto tmp = c->root / (stem + ".o.tmp");
    try {
        auto o = c->store / (source_hash + ".o"), rec = c->store / (source_hash + ".receipt");
        plain_store(rec);
        plain_store(o);
        if (!fs::exists(o) || !fs::exists(rec)) return false;
        std::istringstream in(read(rec, 256));
        std::string magic, source, object;
        if (!(in >> magic >> source >> object) || magic != "LASOBJ1" || source != source_hash) return false;
        link_or_copy(o, tmp);
        if (digest(tmp) != object) {  // (checked as the build's own file: a store file replaced meanwhile can't slip in)
            fs::remove(tmp);
            return false;
        }
        replace(tmp, c->root / (stem + ".o"));
        write(c->root / (stem + ".receipt"), object_receipt(source_hash, object));
        touch(o);
        return true;
    } catch (...) {
        std::error_code ec;
        fs::remove(tmp, ec);
        return false;
    }
}
// After a published build: the least recently used objects go until the store holds at most twice this build's
// objects (this build plus about one more: the other game version, or the build before an update changed the
// compiler or headers). Folders of other build identities are pruned the same way and removed once empty.
// Clear: the whole store (every game folder's objects), so the space really comes back
void store_clear() {
    fs::path root = fs::u8path(g_store);
    if (g_store.empty() || !fs::exists(root)) return;
    plain_store(root);
    for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator(); ++it)
        need(it.depth() < 4 && !is_link(it->path()), "Unsafe object store entry.");
    fs::remove_all(root);
}
void store_prune(BuildCache *c) {
    if (c->store.empty()) return;
    fs::path root = fs::u8path(g_store);
    if (!fs::exists(root)) return;
    plain_store(root);
    uintmax_t mine = 0;
    for (auto &e : fs::directory_iterator(c->root))
        if (e.path().extension() == ".o" && valid_stem(e.path().stem().u8string()) && e.is_regular_file())
            mine += e.file_size();
    struct Entry {
        fs::file_time_type time;
        uintmax_t size;
        fs::path path;
    };
    std::vector<Entry> all;
    uintmax_t total = 0;
    auto old = fs::file_time_type::clock::now() - std::chrono::hours(1);
    for (auto &env : fs::directory_iterator(root)) {
        plain_store(env.path());
        if (!env.is_directory()) continue;
        for (auto &e : fs::directory_iterator(env.path())) {
            plain_store(e.path());
            auto ext = e.path().extension();
            if (ext == ".tmp" || ext == ".writing") {  // (a build that stopped while storing)
                if (e.last_write_time() < old) fs::remove(e.path());
            } else if (ext == ".o" && e.is_regular_file()) {
                all.push_back({e.last_write_time(), e.file_size(), e.path()});
                total += all.back().size;
            }
        }
    }
    std::sort(all.begin(), all.end(), [](const Entry &a, const Entry &b) { return a.time < b.time; });
    for (auto &e : all) {
        if (total <= 2 * mine) break;
        auto rec = e.path;
        rec.replace_extension(".receipt");
        std::error_code ec;
        fs::remove(rec, ec);
        fs::remove(e.path, ec);
        total -= e.size;
    }
    for (auto &env : fs::directory_iterator(root)) {
        std::error_code ec;
        if (env.is_directory() && fs::is_empty(env.path(), ec)) fs::remove(env.path(), ec);
    }
}
std::string generation(BuildCache *c, const char *module, int chunks) {
    need((!strcmp(module, "main") || !strcmp(module, "sdk")) && chunks > 0 && chunks <= 10000,
         "Invalid generated module.");
    std::ostringstream out;
    out << "LASGEN1\n" << chunks << '\n';
    for (int i = 0; i <= chunks; ++i) {
        char name[80];
        if (i == chunks)
            snprintf(name, sizeof name, "%s_table.c", module);
        else
            snprintf(name, sizeof name, "%s_%03d.c", module, i);
        out << name << ' ' << digest(c->root / module / name) << '\n';
    }
    return out.str();
}
std::unique_ptr<BuildCache> acquire(const char *game_dir) {
    auto c = std::make_unique<BuildCache>();
    // The selected game folder may live below /home's symlink or a Windows junction.
    c->root = fs::weakly_canonical(fs::absolute(fs::u8path(game_dir))) / ".gamebuild";
    plain(c->root);
    fs::create_directories(c->root);
    // Keep the lock file in place: unlinking it would let a second builder lock a different file.
    // Closing the OS handle releases ownership even when the application exits during a build.
    auto lock = c->root / ".lock";
    plain(lock);
#ifdef _WIN32
    c->handle =
        CreateFileW(lock.c_str(), GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    need(c->handle != INVALID_HANDLE_VALUE, "This game folder is already being compiled by another process.");
#else
    c->handle = open(lock.c_str(), O_CREAT | O_RDWR, 0600);
    need(c->handle >= 0, "Couldn't open the game folder's build lock.");
    // Only a lock that another process holds stops the build. A file system without locks (Android's SD card through
    // FUSE: flock gives ENOSYS) builds unlocked - it said "already being compiled" there every time, so an update
    // that needed new game code sent the player back to setup.
    if (flock(c->handle, LOCK_EX | LOCK_NB) != 0) {
        need(errno != EWOULDBLOCK, "This game folder is already being compiled by another process.");
        fprintf(stderr, "[gamebuild] no file locks on this file system (%s): building without one\n", strerror(errno));
    }
#endif
    plain_tree(c->root);
    return c;
}
bool library_name(const std::string &s) {
    return s == "lasgame.dll" || s == "lasgame.so" || s == "lasgame.dylib" ||
           s == "lasgame-ios.dylib";  // (the iOS library built on any desktop, runtime/gamebuild.c GAMEBUILD_IOS)
}
void recover(BuildCache *c) {
    // The library and its ID cannot be replaced together. A remaining journal means restore the old pair
    // before a retry or cleanup can discard the backups; repeatable recovery also survives another exit.
    auto journal = c->root / "install-journal";
    if (!fs::exists(journal))
        return;
    std::istringstream in(read(journal, 256));
    std::string magic, name;
    int had_lib, had_id;
    need(bool(in >> magic >> name >> had_lib >> had_id) && magic == "LASINSTALL1" && library_name(name) &&
             (had_lib == 0 || had_lib == 1) && (had_id == 0 || had_id == 1),
         "Invalid interrupted library installation.");
    const char *old[] = {"previous-library", "previous-id"};
    for (int i = 0; i < 2; ++i) {
        auto destination = c->root.parent_path() / (name + (i ? ".id" : ""));
        plain(destination);
        if (i ? had_id : had_lib) {
            auto tmp = c->root / (std::string(old[i]) + ".restore");
            plain(tmp);
            fs::copy_file(c->root / old[i], tmp, fs::copy_options::overwrite_existing);
            replace(tmp, destination);
        } else if (fs::exists(destination))
            fs::remove(destination);
    }
    fs::remove(journal);
}
void clear_old_zig_cache(BuildCache *c) {
    auto old = c->root.parent_path() / ".zigcache";
    if (fs::exists(old)) { plain_tree(old); fs::remove_all(old); }
}
void finish(BuildCache *c) {
    // Only objects and their input identities are useful to the next update. Regeneration is cheap compared
    // with compiling; its receipts cannot remain valid once the generated C has been removed.
    // Keep source/object receipts for content comparison after regeneration, but drop the unfinished-build marker.
    plain_tree(c->root);
    for (auto &e : fs::directory_iterator(c->root)) {
        auto name = e.path().filename().u8string();
        if (name == ".lock" || name == "owner" || name == "identity" || name == "generation-identity") continue;
        auto ext = e.path().extension();
        if ((ext == ".o" || ext == ".receipt") && valid_stem(e.path().stem().u8string())) continue;
        fs::remove_all(e.path());
    }
    clear_old_zig_cache(c);
}
} // namespace
extern "C" BuildCache *build_cache_open(const char *game_dir, const char *spec, const char *const *inputs, int n,
                                        char *why, size_t cap) {
    try {
        auto c = acquire(game_dir);
        auto owner = c->root / "owner";
        if (fs::exists(owner))
            need(read(owner, 64) == "LASBUILD3\n", "Unknown build cache; clear it from System and retry.");
        else {
            // Pre-receipt beta_5 caches are ours too; upgrade them without asking every existing player to clear.
            recover(c.get());
            for (auto &e : fs::directory_iterator(c->root))
                if (e.path().filename() != ".lock") fs::remove_all(e.path());
            write(owner, "LASBUILD3\n");
        }
        recover(c.get());
        CacheSha256 key;
        key.add(spec, strlen(spec) + 1);
        for (int i = 0; i < n; ++i) {
            auto h = digest(fs::canonical(fs::u8path(inputs[i])));
            key.add(h.data(), h.size());
        }
        std::string key_hex = key.finish(), identity = "LASBUILD3\n" + key_hex + "\n";
        if (!g_store.empty()) c->store = fs::u8path(g_store) / key_hex.substr(0, 32);
        auto record = c->root / "identity";
        if (!fs::exists(record) || read(record, 128) != identity) {
            for (auto &e : fs::directory_iterator(c->root))
                if (e.path().filename() != ".lock" && e.path().filename() != "owner")
                    fs::remove_all(e.path());
            write(record, identity);
        }
        write(c->root / "in-progress", "LASBUILD3\n");
        return c.release();
    } catch (const std::exception &e) {
        error(why, cap, e);
        return NULL;
    }
}
// A changed generator invalidates source receipts, but retains object receipts to compare regenerated C.
extern "C" bool build_cache_prepare_generation(BuildCache *c, const char *spec, const char *const *inputs, int n,
                                                char *why, size_t cap) {
    try {
        CacheSha256 key;
        key.add(spec, strlen(spec) + 1);
        for (int i = 0; i < n; ++i) {
            auto h = digest(fs::canonical(fs::u8path(inputs[i])));
            key.add(h.data(), h.size());
        }
        std::string identity = "LASGENKEY1\n" + key.finish() + "\n";
        auto record = c->root / "generation-identity";
        if (!fs::exists(record) || read(record, 128) != identity) {
            for (const char *name : {"main.generation", "sdk.generation", "main", "sdk"})
                fs::remove_all(c->root / name);
            write(record, identity);
        }
        return true;
    } catch (const std::exception &e) {
        error(why, cap, e);
        return false;
    }
}
extern "C" void build_cache_close(BuildCache *c) {
    delete c;
}
extern "C" void build_cache_failed(BuildCache *c) {
    std::error_code ec;
    fs::remove(c->root / "in-progress", ec); // A reported failure is a normal retry, not an interrupted build.
}
extern "C" bool build_cache_resumable(const char *game_dir) {
    try {
        auto root = fs::weakly_canonical(fs::absolute(fs::u8path(game_dir))) / ".gamebuild";
        return read(root / "owner", 64) == "LASBUILD3\n" && read(root / "in-progress", 64) == "LASBUILD3\n";
    } catch (...) { return false; }
}
extern "C" bool build_cache_present(const char *game_dir) {
    try {
        auto game = fs::weakly_canonical(fs::absolute(fs::u8path(game_dir)));
        if (fs::exists(game / ".zigcache")) return true;
        std::error_code ec;
        if (!g_store.empty() && fs::exists(fs::u8path(g_store), ec) && !fs::is_empty(fs::u8path(g_store), ec))
            return true;
        for (auto &e : fs::directory_iterator(game / ".gamebuild", ec)) {
            auto name = e.path().filename();
            if (name != ".lock" && name != "owner") return true;
        }
        return false;
    } catch (...) { return false; }
}
extern "C" bool build_cache_generation(BuildCache *c, const char *module, int *chunks) {
    try {
        need(!strcmp(module, "main") || !strcmp(module, "sdk"), "Invalid module name.");
        auto record = read(c->root / (std::string(module) + ".generation"));
        std::istringstream in(record);
        std::string magic;
        int n;
        need(bool(in >> magic >> n) && magic == "LASGEN1", "Invalid generation record.");
        if (record != generation(c, module, n))
            return false;
        *chunks = n;
        return true;
    } catch (...) {
        return false;
    }
}
extern "C" bool build_cache_save_generation(BuildCache *c, const char *module, int chunks, char *why, size_t cap) {
    try {
        auto data = generation(c, module, chunks);
        write(c->root / (std::string(module) + ".generation"), data);
        return true;
    } catch (const std::exception &e) {
        error(why, cap, e);
        return false;
    }
}
extern "C" void build_cache_set_store(const char *dir) {
    g_store = dir ? dir : "";
}
extern "C" int build_cache_object(BuildCache *c, const char *stem, const char *source, bool shared,
                                  char source_hash[65]) {
    try {
        auto h = digest(fs::u8path(source));
        memcpy(source_hash, h.c_str(), 65);
    } catch (...) {
        return -1;
    }
    if (!valid_stem(stem)) return 0;
    try {
        auto obj = c->root / (std::string(stem) + ".o");
        auto object = digest(obj);
        if (read(c->root / (std::string(stem) + ".receipt"), 256) == object_receipt(source_hash, object)) {
            if (shared) store_put(c, obj, source_hash, object);  // (objects from before the store, too)
            return 1;
        }
    } catch (...) {
    }
    return shared && store_get(c, stem, source_hash) ? 1 : 0;
}
extern "C" bool build_cache_save_object(BuildCache *c, const char *stem, const char *source, const char *source_hash,
                                        bool shared, char *why, size_t cap) {
    try {
        need(valid_stem(stem), "Invalid object name.");
        need(digest(fs::u8path(source)) == source_hash, "Generated source changed while being compiled.");
        auto tmp = c->root / (std::string(stem) + ".o.tmp"), obj = c->root / (std::string(stem) + ".o");
        need(fs::file_size(tmp) > 0, "The compiler did not produce an object.");
        auto hash = digest(tmp);
        replace(tmp, obj);
        write(c->root / (std::string(stem) + ".receipt"), object_receipt(source_hash, hash));
        if (shared) store_put(c, obj, source_hash, hash);
        return true;
    } catch (const std::exception &e) {
        error(why, cap, e);
        return false;
    }
}
extern "C" bool build_cache_publish(BuildCache *c, const char *name, const char *runtime_id,
                                    char *why, size_t cap) {
    try {
        need(library_name(name), "Invalid game library filename.");
        auto lib = c->root.parent_path() / name, id = lib;
        id += ".id";
        plain(lib);
        plain(id);
        auto tmp = c->root / (std::string(name) + ".tmp");
        need(fs::file_size(tmp) > 0, "The linker did not produce a game library.");
        plain(tmp);
        write(c->root / "next-id", std::string(runtime_id) + "\n");
        bool had_lib = fs::exists(lib), had_id = fs::exists(id);
        if (had_lib)
            fs::copy_file(lib, c->root / "previous-library", fs::copy_options::overwrite_existing);
        if (had_id)
            fs::copy_file(id, c->root / "previous-id", fs::copy_options::overwrite_existing);
        // Record recovery information before replacing either installed file. Removing it commits the pair.
        write(c->root / "install-journal",
              std::string("LASINSTALL1\n") + name + "\n" + (had_lib ? "1" : "0") + " " + (had_id ? "1" : "0") + "\n");
        replace(tmp, lib);
        replace(c->root / "next-id", id);
        fs::remove(c->root / "install-journal");
        std::error_code ec;
        fs::remove(c->root / "previous-library", ec);
        fs::remove(c->root / "previous-id", ec);
        try { finish(c); }
        catch (const std::exception &e) { // The installed library is already good; cleanup can be retried with Clear.
            fprintf(stderr, "[gamebuild] cache cleanup: %s\n", e.what());
            build_cache_failed(c);
        }
        try { store_prune(c); }
        catch (const std::exception &e) { fprintf(stderr, "[gamebuild] object store cleanup: %s\n", e.what()); }
        return true;
    } catch (const std::exception &e) {
        error(why, cap, e);
        try {
            recover(c);
        } catch (const std::exception &rollback) {
            error(why, cap, rollback);
        }
        return false;
    }
}

extern "C" bool build_cache_clear(const char *game_dir, char *why, size_t cap) {
    try {
        auto game = fs::weakly_canonical(fs::absolute(fs::u8path(game_dir)));
        if (!fs::exists(game / ".gamebuild")) {  // (nothing to lock: don't create the cache just to clear it)
            auto old = game / ".zigcache";
            if (fs::exists(old)) { plain_tree(old); fs::remove_all(old); }
            store_clear();
            return true;
        }
        auto c = acquire(game_dir);
        store_clear();
        // Finish rollback before deleting the only copy of a previously working library.
        recover(c.get());
        clear_old_zig_cache(c.get());
        for (auto &e : fs::directory_iterator(c->root))
            if (e.path().filename() != ".lock")
                fs::remove_all(e.path());
        write(c->root / "owner", "LASBUILD3\n");
        return true;
    } catch (const std::exception &e) {
        error(why, cap, e);
        return false;
    }
}
extern "C" bool build_cache_file_sha256(const char *path, char out[65]) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    CacheSha256 hash;
    static thread_local char block[1 << 16];
    size_t n;
    while ((n = fread(block, 1, sizeof block, f)) > 0) hash.add(block, n);
    bool ok = !ferror(f);
    fclose(f);
    if (ok) snprintf(out, 65, "%s", hash.finish().c_str());
    return ok;
}
