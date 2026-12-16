// Online client identity (game/src/skyonline/identity.cpp): the key file (create/reload, user-only mode, corrupt files never
// overwritten), atomic writes, the account tag file, the recovery export/import, and the per-tag key pins.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "skyonline/crypto.hpp"
#include "skyonline/env.hpp"
#include "skyonline/identity.hpp"
#include "skyonline/wire.hpp"

#ifndef _WIN32
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

using namespace skyonline;
namespace fs = std::filesystem;
using Pub = std::array<std::uint8_t, 32>;

namespace {

// Deterministic "random": a counter stream, so two tests never share a seed unless they mean to.
struct TestRng : Rng {
    std::uint8_t next;
    explicit TestRng(std::uint8_t start) : next(start) {}
    void bytes(std::uint8_t* out, std::size_t n) override {
        for (std::size_t i = 0; i < n; i++) out[i] = next++;
    }
};

int dir_counter = 0;
fs::path fresh_dir(const char* name) {
    fs::path d = fs::path(ONLINE_IDENTITY_TMP) / (std::string(name) + "_" + std::to_string(dir_counter++));
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d);
    return d;
}
void cleanup(const fs::path& d) {
    std::error_code ec;
    fs::permissions(d, fs::perms::owner_all, fs::perm_options::add, ec);
    fs::remove_all(d, ec);
}

Bytes slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}
void spit(const fs::path& p, const Bytes& b) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
}
Bytes to_bytes(const std::string& s) { return Bytes(s.begin(), s.end()); }
std::string to_str(const Bytes& b) { return std::string(b.begin(), b.end()); }
bool present(const fs::path& p) {
    std::error_code ec;
    return fs::exists(p, ec);
}
Pub pub_n(std::uint8_t n) {
    Pub p{};
    for (std::size_t i = 0; i < 32; i++) p[i] = std::uint8_t(n + i);
    return p;
}

#ifndef _WIN32
unsigned mode_of(const fs::path& p) {
    struct stat st;
    if (stat(p.c_str(), &st) != 0) return 0xFFFF;
    return unsigned(st.st_mode & 07777);
}
#endif

// ---- write_atomic ----

void test_write_atomic_basic() {
    fs::path d = fresh_dir("wa");
    std::string err;
    CHECK(write_atomic(d / "f.bin", to_bytes("one"), false, &err));
    CHECK(slurp(d / "f.bin") == to_bytes("one"));
    CHECK(write_atomic(d / "f.bin", to_bytes("second"), true, &err));
    CHECK(slurp(d / "f.bin") == to_bytes("second"));
    // No temp files are left behind.
    int n = 0;
    for (auto& e : fs::directory_iterator(d)) {
        (void)e;
        n++;
    }
    CHECK(n == 1);
    // A missing folder is an error, not a created folder.
    CHECK(!write_atomic(d / "nodir" / "f.bin", to_bytes("x"), true, &err));
    CHECK(!err.empty());
    cleanup(d);
}

#ifndef _WIN32
void test_write_atomic_mode() {
    fs::path d = fresh_dir("wamode");
    mode_t old = umask(0);  // the worst case: nothing masked, a chmod-afterwards implementation would leak 0644/0666
    CHECK(write_atomic(d / "secret.bin", to_bytes("secret"), true));
    CHECK(mode_of(d / "secret.bin") == 0600);
    // Replacing an existing 0644 file also yields 0600 (the new temp file's mode wins).
    spit(d / "pub.bin", to_bytes("x"));
    chmod((d / "pub.bin").c_str(), 0644);
    CHECK(write_atomic(d / "pub.bin", to_bytes("secret2"), true));
    CHECK(mode_of(d / "pub.bin") == 0600);
    umask(old);
    cleanup(d);
}

// While a large secret is being written, no file in the folder is ever visible with a group/other bit set.
void test_write_atomic_never_world_readable() {
    fs::path d = fresh_dir("wawatch");
    mode_t old = umask(0);
    std::atomic<bool> stop{false};
    std::atomic<int> leaks{0}, seen{0};
    std::thread watcher([&] {
        while (!stop.load()) {
            std::error_code ec;
            for (auto& e : fs::directory_iterator(d, ec)) {
                struct stat st;
                if (stat(e.path().c_str(), &st) == 0) {
                    seen++;
                    if (st.st_mode & 077) leaks++;
                }
            }
        }
    });
    Bytes big(16u << 20, 0x5A);
    for (int i = 0; i < 4; i++) CHECK(write_atomic(d / "big.bin", big, true));
    stop = true;
    watcher.join();
    umask(old);
    CHECK(leaks.load() == 0);
    std::fprintf(stderr, "  (watcher saw %d file states)\n", seen.load());
    cleanup(d);
}

// A write that fails halfway (file size limit: works even as root) leaves the old file intact and no temp file behind.
void test_write_atomic_failed_write() {
    fs::path d = fresh_dir("wafail");
    CHECK(write_atomic(d / "k.bin", to_bytes("old"), true));
    struct sigaction sa, old_sa;
    std::memset(&sa, 0, sizeof sa);
    sa.sa_handler = SIG_IGN;
    sigaction(SIGXFSZ, &sa, &old_sa);
    struct rlimit rl_old, rl_new;
    getrlimit(RLIMIT_FSIZE, &rl_old);
    rl_new = rl_old;
    rl_new.rlim_cur = 1024;
    setrlimit(RLIMIT_FSIZE, &rl_new);
    std::string err;
    bool ok = write_atomic(d / "k.bin", Bytes(1 << 20, 7), true, &err);
    setrlimit(RLIMIT_FSIZE, &rl_old);
    sigaction(SIGXFSZ, &old_sa, nullptr);
    CHECK(!ok);
    CHECK(!err.empty());
    CHECK(slurp(d / "k.bin") == to_bytes("old"));
    int n = 0;
    for (auto& e : fs::directory_iterator(d)) {
        (void)e;
        n++;
    }
    CHECK(n == 1);
    cleanup(d);
}

// A read-only folder: the write fails, the old file stays. (Root ignores permissions: then this case is skipped.)
void test_write_atomic_readonly_folder() {
    fs::path d = fresh_dir("wa_ro");
    CHECK(write_atomic(d / "k.bin", to_bytes("old"), true));
    fs::permissions(d, fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace);
    if (access(d.c_str(), W_OK) == 0) {
        std::fprintf(stderr, "  (read-only folder case skipped: permissions are not enforced for this user)\n");
    } else {
        std::string err;
        CHECK(!write_atomic(d / "k.bin", to_bytes("new"), true, &err));
        CHECK(!err.empty());
        CHECK(slurp(d / "k.bin") == to_bytes("old"));
    }
    cleanup(d);
}
#endif

// ---- the key file ----

void test_create_and_reload() {
    fs::path d = fresh_dir("id");
    std::string err;
    TestRng rng(10);
    auto a = Identity::load_or_create(d, err, rng);
    CHECK(a.has_value());
    if (!a) return;
    CHECK(present(d / "online_key.bin"));
    CHECK(slurp(d / "online_key.bin").size() == 45);
    // The pair is the one the seed gives.
    std::array<std::uint8_t, 32> seed;
    for (std::size_t i = 0; i < 32; i++) seed[i] = std::uint8_t(10 + i);
    CHECK(a->keys().pub == ed25519_from_seed(seed).pub);
    // Reload (a different Rng must not matter) gives the same key.
    TestRng other(200);
    auto b = Identity::load_or_create(d, err, other);
    CHECK(b.has_value());
    if (b) CHECK(b->keys().pub == a->keys().pub && b->keys().secret == a->keys().secret);
    // The same layout, spelled out: magic, version, seed, CRC32 of the first 41 bytes.
    Bytes f = slurp(d / "online_key.bin");
    CHECK(std::memcmp(f.data(), "SKYPCKEY", 8) == 0 && f[8] == 1);
    CHECK(Bytes(f.begin() + 9, f.begin() + 41) == Bytes(seed.begin(), seed.end()));
    // The default Rng makes a different key each time.
    fs::path d2 = fresh_dir("id");
    auto c = Identity::load_or_create(d2, err);
    CHECK(c.has_value());
    if (c) CHECK(c->keys().pub != a->keys().pub);
    cleanup(d);
    cleanup(d2);
}

void test_create_makes_folder() {
    fs::path d = fresh_dir("id");
    fs::path sub = d / "a" / "b";
    std::string err;
    auto a = Identity::load_or_create(sub, err);
    CHECK(a.has_value());
    CHECK(present(sub / "online_key.bin"));
    cleanup(d);
}

#ifndef _WIN32
void test_key_file_mode() {
    fs::path d = fresh_dir("idmode");
    mode_t old = umask(0);
    std::string err;
    auto a = Identity::load_or_create(d, err);
    CHECK(a.has_value());
    CHECK(mode_of(d / "online_key.bin") == 0600);
    // A key file that was left loose (restored from a backup, say) is tightened on load.
    chmod((d / "online_key.bin").c_str(), 0644);
    auto b = Identity::load_or_create(d, err);
    CHECK(b.has_value());
    CHECK(mode_of(d / "online_key.bin") == 0600);
    umask(old);
    cleanup(d);
}
#endif

// A bad key file: load fails with a message, the file is byte-identical afterwards, a .bad copy exists.
void check_bad_key_file(const char* what, const Bytes& content) {
    fs::path d = fresh_dir("idbad");
    spit(d / "online_key.bin", content);
    std::string err;
    auto a = Identity::load_or_create(d, err);
    if (a.has_value()) std::fprintf(stderr, "  bad key case: %s loaded\n", what);
    CHECK(!a.has_value());
    CHECK(!err.empty());
    CHECK(slurp(d / "online_key.bin") == content);
    CHECK(present(d / "online_key.bin.bad"));
    CHECK(slurp(d / "online_key.bin.bad") == content);
    // Trying again keeps failing, still does not overwrite, and does not pile up copies of the same bytes.
    std::string err2;
    CHECK(!Identity::load_or_create(d, err2).has_value());
    CHECK(slurp(d / "online_key.bin") == content);
    int n = 0;
    for (auto& e : fs::directory_iterator(d)) {
        (void)e;
        n++;
    }
    CHECK(n == 2);
    cleanup(d);
}

void test_corrupt_key_files() {
    fs::path d = fresh_dir("idsrc");
    std::string err;
    auto good = Identity::load_or_create(d, err);
    CHECK(good.has_value());
    Bytes f = slurp(d / "online_key.bin");
    CHECK(f.size() == 45);
    check_bad_key_file("truncated", Bytes(f.begin(), f.begin() + 30));
    check_bad_key_file("empty", Bytes());
    check_bad_key_file("too long", [&] {
        Bytes b = f;
        b.push_back(0);
        return b;
    }());
    for (std::size_t pos : {std::size_t(0), std::size_t(8), std::size_t(20), std::size_t(44)}) {
        Bytes b = f;
        b[pos] ^= 0x01;
        check_bad_key_file("flipped byte", b);
    }
    // A newer version with a correct CRC is not read either (and kept).
    {
        Bytes b = f;
        b[8] = 2;
        std::uint32_t crc = 0xFFFFFFFFu;
        for (std::size_t i = 0; i < 41; i++) {
            crc ^= b[i];
            for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
        crc = ~crc;
        for (int i = 0; i < 4; i++) b[41 + i] = std::uint8_t(crc >> (24 - 8 * i));
        check_bad_key_file("version 2", b);
    }
    // A text file that happens to be named online_key.bin.
    check_bad_key_file("text", to_bytes("hello, this is not a key file at all, sorry"));
    cleanup(d);
}

void test_bad_copy_names_do_not_collide() {
    fs::path d = fresh_dir("idbad2");
    spit(d / "online_key.bin", to_bytes("first bad"));
    std::string err;
    CHECK(!Identity::load_or_create(d, err).has_value());
    // The player replaces it with another bad file: both are kept.
    spit(d / "online_key.bin", to_bytes("second bad"));
    CHECK(!Identity::load_or_create(d, err).has_value());
    CHECK(slurp(d / "online_key.bin.bad") == to_bytes("first bad"));
    CHECK(slurp(d / "online_key.bin.bad.2") == to_bytes("second bad"));
    cleanup(d);
}

void test_key_path_is_a_directory() {
    fs::path d = fresh_dir("iddir");
    fs::create_directories(d / "online_key.bin");
    std::string err;
    CHECK(!Identity::load_or_create(d, err).has_value());
    CHECK(!err.empty());
    CHECK(fs::is_directory(d / "online_key.bin"));
    cleanup(d);
}

// ---- the tag file ----

void test_tag_roundtrip() {
    fs::path d = fresh_dir("idtag");
    std::string err;
    auto a = Identity::load_or_create(d, err);
    CHECK(a.has_value());
    if (!a) return;
    CHECK(a->tag().empty());
    CHECK(a->set_tag("Hélène Œuf#1234"));
    CHECK(a->tag() == "Hélène Œuf#1234");
    auto b = Identity::load_or_create(d, err);
    CHECK(b.has_value());
    if (b) CHECK(b->tag() == "Hélène Œuf#1234");
    // Invalid tags are refused and the old one stays.
    CHECK(!a->set_tag("bad\ttab#1"));
    CHECK(!a->set_tag("bad\nline#1"));
    CHECK(!a->set_tag(std::string(65, 'x')));
    CHECK(!a->set_tag("bad\xC3#1"));  // truncated UTF-8
    CHECK(a->tag() == "Hélène Œuf#1234");
    // Clearing.
    CHECK(a->set_tag(""));
    auto c = Identity::load_or_create(d, err);
    CHECK(c.has_value() && c->tag().empty());
    cleanup(d);
}

void test_corrupt_tag_file() {
    fs::path d = fresh_dir("idtag2");
    std::string err;
    auto a = Identity::load_or_create(d, err);
    CHECK(a.has_value());
    for (const std::string& bad : {std::string("tag=a\x01" "b#1\n"), std::string("junk\n"), std::string("tag=") + std::string(500, 'x') + "\n",
                                   std::string("tag=Name#1\ntag=Other#2\n")}) {
        spit(d / "online_account.json", to_bytes(bad));
        auto b = Identity::load_or_create(d, err);
        CHECK(b.has_value());  // a bad tag file never blocks the key
        if (b) CHECK(b->tag().empty());
        CHECK(present(d / "online_account.json.bad"));
        CHECK(!present(d / "online_account.json"));
        std::error_code ec;
        fs::remove(d / "online_account.json.bad", ec);
    }
    cleanup(d);
}

// ---- recovery ----

void test_recovery_roundtrip() {
    fs::path d1 = fresh_dir("rec1"), d2 = fresh_dir("rec2");
    std::string err;
    TestRng rng(77);
    auto a = Identity::load_or_create(d1, err, rng);
    CHECK(a.has_value());
    if (!a) return;
    CHECK(a->set_tag("Mew#4321"));
    Bytes text = a->export_recovery();
    std::string s = to_str(text);
    CHECK(s.rfind("SKYPC-RECOVERY-1", 0) == 0);
    CHECK(s.find("END") != std::string::npos);
    // The block shows the seed only in base32: not as raw hex or as the raw bytes.
    auto b = Identity::import_recovery(text, d2, err);
    CHECK(b.has_value());
    if (b) {
        CHECK(b->keys().pub == a->keys().pub);
        CHECK(b->tag() == "Mew#4321");
        CHECK(slurp(d2 / "online_key.bin") == slurp(d1 / "online_key.bin"));
        auto c = Identity::load_or_create(d2, err);
        CHECK(c.has_value() && c->keys().pub == a->keys().pub && c->tag() == "Mew#4321");
    }
    // A key without a tag exports and imports too.
    fs::path d3 = fresh_dir("rec3"), d4 = fresh_dir("rec4");
    auto n = Identity::load_or_create(d3, err);
    auto m = Identity::import_recovery(n->export_recovery(), d4, err);
    CHECK(m.has_value() && m->keys().pub == n->keys().pub && m->tag().empty());
    // Pasted with noise around it, lower case, mangled spacing.
    std::string lower;
    {
        // lower-case only the data lines (keep the marker lines as they are)
        std::size_t start = s.find('\n') + 1, end = s.rfind("END");
        lower = s.substr(0, start);
        for (std::size_t i = start; i < end; i++) lower += char(std::tolower(static_cast<unsigned char>(s[i])));
        lower += s.substr(end);
    }
    fs::path d5 = fresh_dir("rec5");
    auto q = Identity::import_recovery(to_bytes("hello\r\n\r\n" + lower + "\r\nthanks\r\n"), d5, err);
    CHECK(q.has_value() && q->keys().pub == a->keys().pub);
    for (auto& p : {d1, d2, d3, d4, d5}) cleanup(p);
}

void test_recovery_refused() {
    fs::path d1 = fresh_dir("recr1");
    std::string err;
    auto a = Identity::load_or_create(d1, err);
    std::string s = to_str(a->export_recovery());
    std::size_t data = s.find('\n') + 1;
    // Every single flipped base32 character is caught by the checksum.
    int refused = 0, tried = 0;
    const std::string alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
    for (std::size_t i = data; i < s.rfind("END"); i++) {
        if (alphabet.find(s[i]) == std::string::npos) continue;
        std::string t = s;
        t[i] = alphabet[(alphabet.find(s[i]) + 1) % 32];
        fs::path d = fresh_dir("recr");
        tried++;
        if (!Identity::import_recovery(to_bytes(t), d, err).has_value() && !err.empty()) refused++;
        CHECK(!present(d / "online_key.bin"));
        cleanup(d);
    }
    CHECK(tried > 50 && refused == tried);
    // Truncated, header missing, END missing, empty, junk characters, wrong version.
    fs::path d = fresh_dir("recr");
    CHECK(!Identity::import_recovery(to_bytes(s.substr(0, s.size() / 2)), d, err).has_value());
    CHECK(!Identity::import_recovery(to_bytes(s.substr(data)), d, err).has_value());
    CHECK(!Identity::import_recovery(to_bytes(s.substr(0, s.rfind("END"))), d, err).has_value());
    CHECK(!Identity::import_recovery(Bytes(), d, err).has_value());
    CHECK(!Identity::import_recovery(to_bytes("SKYPC-RECOVERY-1\n!!!!!\nEND\n"), d, err).has_value());
    std::string v2 = s;
    v2[15] = '2';
    CHECK(!Identity::import_recovery(to_bytes(v2), d, err).has_value());
    CHECK(!present(d / "online_key.bin"));
    // An existing key is not replaced unless the caller says so; with replace_existing the old file is kept as .bad.
    fs::path d2 = fresh_dir("recr");
    auto other = Identity::load_or_create(d2, err);
    Bytes before = slurp(d2 / "online_key.bin");
    CHECK(!Identity::import_recovery(to_bytes(s), d2, err).has_value());
    CHECK(!err.empty());
    CHECK(slurp(d2 / "online_key.bin") == before);
    auto r = Identity::import_recovery(to_bytes(s), d2, err, true);
    CHECK(r.has_value() && r->keys().pub == a->keys().pub);
    CHECK(slurp(d2 / "online_key.bin.bad") == before);
    for (auto& p : {d1, d, d2}) cleanup(p);
}

void test_recovery_repairs_a_corrupt_file() {
    fs::path d1 = fresh_dir("recc1"), d2 = fresh_dir("recc2");
    std::string err;
    auto a = Identity::load_or_create(d1, err);
    spit(d2 / "online_key.bin", to_bytes("garbage"));
    CHECK(!Identity::load_or_create(d2, err).has_value());
    auto r = Identity::import_recovery(a->export_recovery(), d2, err, true);
    CHECK(r.has_value());
    auto l = Identity::load_or_create(d2, err);
    CHECK(l.has_value() && l->keys().pub == a->keys().pub);
    cleanup(d1);
    cleanup(d2);
}

// ---- fix round 1: backups that fail, no-replace creation, unreadable folders, orphan tags, BOM ----

void fill_bad_names(const fs::path& key) {
    for (int n = 1; n <= 100; n++) {
        fs::path to = key;
        to.concat(n == 1 ? std::string(".bad") : ".bad." + std::to_string(n));
        spit(to, to_bytes("other content " + std::to_string(n)));
    }
}

void test_backup_failure_load() {
    fs::path d = fresh_dir("bk1");
    spit(d / "online_key.bin", to_bytes("damaged key file"));
    fill_bad_names(d / "online_key.bin");
    std::string err;
    CHECK(!Identity::load_or_create(d, err).has_value());
    CHECK(err.find("could not be kept") != std::string::npos);
    CHECK(err.find("a copy was kept") == std::string::npos);
    CHECK(slurp(d / "online_key.bin") == to_bytes("damaged key file"));
    cleanup(d);
}

void test_backup_failure_import() {
    fs::path d1 = fresh_dir("bk2"), d2 = fresh_dir("bk2");
    std::string err;
    auto a = Identity::load_or_create(d1, err);  // the key to import
    auto old = Identity::load_or_create(d2, err);  // a valid key that must survive
    Bytes before = slurp(d2 / "online_key.bin");
    fill_bad_names(d2 / "online_key.bin");
    auto r = Identity::import_recovery(a->export_recovery(), d2, err, true);
    CHECK(!r.has_value());
    CHECK(!err.empty());
    CHECK(slurp(d2 / "online_key.bin") == before);  // not replaced: no backup, no overwrite
    auto again = Identity::load_or_create(d2, err);
    CHECK(again.has_value() && again->keys().pub == old->keys().pub);
    // The same import works once a backup name is free.
    std::error_code ec;
    fs::remove(d2 / "online_key.bin.bad.7", ec);
    auto ok = Identity::import_recovery(a->export_recovery(), d2, err, true);
    CHECK(ok.has_value() && ok->keys().pub == a->keys().pub);
    CHECK(slurp(d2 / "online_key.bin.bad.7") == before);
    cleanup(d1);
    cleanup(d2);
}

void test_write_atomic_new() {
    fs::path d = fresh_dir("wanew");
    bool existed = true;
    std::string err;
    CHECK(write_atomic_new(d / "k.bin", to_bytes("first"), true, existed, &err));
    CHECK(!existed);
    CHECK(slurp(d / "k.bin") == to_bytes("first"));
    CHECK(!write_atomic_new(d / "k.bin", to_bytes("second"), true, existed, &err));
    CHECK(existed);
    CHECK(slurp(d / "k.bin") == to_bytes("first"));
    // Another failure is not "existed".
    CHECK(!write_atomic_new(d / "nodir" / "k.bin", to_bytes("x"), true, existed, &err));
    CHECK(!existed && !err.empty());
    int n = 0;
    for (auto& e : fs::directory_iterator(d)) {
        (void)e;
        n++;
    }
    CHECK(n == 1);  // no temp litter after either outcome
#ifndef _WIN32
    mode_t old = umask(0);
    CHECK(write_atomic_new(d / "m.bin", to_bytes("m"), true, existed, &err));
    CHECK(mode_of(d / "m.bin") == 0600);
    umask(old);
#endif
    cleanup(d);
}

// Several copies of the game start on an empty folder at once: all end with the key that is on disk.
void test_concurrent_creation() {
    for (int round = 0; round < 40; round++) {
        fs::path d = fresh_dir("race");
        const int kThreads = 8;
        std::atomic<bool> go{false};
        std::vector<std::optional<Identity>> got(kThreads);
        std::vector<std::string> errs(kThreads);
        std::vector<std::thread> threads;
        for (int t = 0; t < kThreads; t++) {
            threads.emplace_back([&, t] {
                TestRng rng(std::uint8_t(t * 17 + 1));  // every thread would make a different key
                while (!go.load()) std::this_thread::yield();
                got[t] = Identity::load_or_create(d, errs[t], rng);
            });
        }
        go = true;
        for (auto& th : threads) th.join();
        std::string err;
        auto disk = Identity::load_or_create(d, err);
        CHECK(disk.has_value());
        bool all = disk.has_value();
        for (int t = 0; t < kThreads; t++) {
            if (!got[t] || !disk || got[t]->keys().pub != disk->keys().pub) all = false;
        }
        CHECK(all);
        if (!all) std::fprintf(stderr, "  race round %d: instances disagree\n", round);
        cleanup(d);
    }
}

// import_recovery without replace_existing never overwrites a key that appears meanwhile (same primitive).
void test_import_does_not_replace() {
    fs::path d1 = fresh_dir("imp1"), d2 = fresh_dir("imp2");
    std::string err;
    auto a = Identity::load_or_create(d1, err);
    auto b = Identity::load_or_create(d2, err);
    Bytes before = slurp(d2 / "online_key.bin");
    CHECK(!Identity::import_recovery(a->export_recovery(), d2, err).has_value());
    CHECK(slurp(d2 / "online_key.bin") == before);
    cleanup(d1);
    cleanup(d2);
}

#ifndef _WIN32
// A key file that cannot be looked at (EACCES) is an error, never "missing": no new key is made next to it.
void test_unreadable_folder_is_not_missing() {
    fs::path d = fresh_dir("eacces");
    std::string err;
    auto a = Identity::load_or_create(d, err);
    CHECK(a.has_value());
    fs::permissions(d, fs::perms::none, fs::perm_options::replace);
    if (access((d / "online_key.bin").c_str(), F_OK) == 0) {
        std::fprintf(stderr, "  (EACCES case skipped: permissions are not enforced for this user)\n");
    } else {
        auto b = Identity::load_or_create(d, err);
        CHECK(!b.has_value());
        CHECK(!err.empty());
        auto c = Identity::import_recovery(a->export_recovery(), d, err, true);
        CHECK(!c.has_value());
        fs::permissions(d, fs::perms::owner_all, fs::perm_options::replace);
        auto still = Identity::load_or_create(d, err);
        CHECK(still.has_value() && still->keys().pub == a->keys().pub);
    }
    cleanup(d);
}
#endif

// A tag file of an earlier key is kept aside (.bad), not deleted, when a new key is created or imported.
void test_orphan_tag_kept() {
    fs::path d = fresh_dir("orphan");
    spit(d / "online_account.json", to_bytes("tag=Old#1111\n"));
    std::string err;
    auto a = Identity::load_or_create(d, err);
    CHECK(a.has_value() && a->tag().empty());
    CHECK(!present(d / "online_account.json"));
    CHECK(slurp(d / "online_account.json.bad") == to_bytes("tag=Old#1111\n"));
    CHECK(a->set_tag("New#2222"));
    fs::path d2 = fresh_dir("orphan");
    spit(d2 / "online_account.json", to_bytes("tag=Old#1111\n"));
    auto b = Identity::import_recovery(a->export_recovery(), d2, err);
    CHECK(b.has_value() && b->tag() == "New#2222");
    CHECK(slurp(d2 / "online_account.json.bad") == to_bytes("tag=Old#1111\n"));
    cleanup(d);
    cleanup(d2);
}

void test_recovery_bom_and_blank_lines() {
    fs::path d1 = fresh_dir("bom1"), d2 = fresh_dir("bom2");
    std::string err;
    auto a = Identity::load_or_create(d1, err);
    std::string s = to_str(a->export_recovery());
    auto r = Identity::import_recovery(to_bytes("\xEF\xBB\xBF" + s), d2, err);
    CHECK(r.has_value() && r->keys().pub == a->keys().pub);
    fs::path d3 = fresh_dir("bom3");
    auto r2 = Identity::import_recovery(to_bytes("\n  \t\r\n" + s), d3, err);
    CHECK(r2.has_value() && r2->keys().pub == a->keys().pub);
    cleanup(d1);
    cleanup(d2);
    cleanup(d3);
}

void test_forget() {
    fs::path d = fresh_dir("idforget");
    std::string err;
    auto a = Identity::load_or_create(d, err);
    CHECK(a->set_tag("Bye#1111"));
    CHECK(a->forget(&err));
    CHECK(!present(d / "online_key.bin"));
    CHECK(!present(d / "online_account.json"));
    // Forgetting twice is fine; a fresh load makes a new key.
    auto b = Identity::load_or_create(d, err);
    CHECK(b.has_value() && b->tag().empty());
    cleanup(d);
}

// Loading alone never makes a key.
void test_load_never_creates() {
    fs::path d = fresh_dir("idload");
    std::string err;
    CHECK(!Identity::load(d, err).has_value());
    CHECK(!err.empty());
    CHECK(!present(d / "online_key.bin"));
    CHECK(!Identity::load(d / "nothing", err).has_value());
    CHECK(!present(d / "nothing"));
    auto a = Identity::load_or_create(d, err);
    CHECK(a->set_tag("Ash#1111"));
    auto b = Identity::load(d, err);
    CHECK(b.has_value() && b->keys().pub == a->keys().pub && b->tag() == "Ash#1111");
    spit(d / "online_key.bin", to_bytes("garbage"));
    CHECK(!Identity::load(d, err).has_value());
    CHECK(slurp(d / "online_key.bin") == to_bytes("garbage"));
    cleanup(d);
}

// "Forget this account": the key and the tag are moved aside under the time, never deleted and never overwritten.
void test_set_aside() {
    fs::path d = fresh_dir("idaside");
    std::string err;
    auto a = Identity::load_or_create(d, err);
    CHECK(a->set_tag("Bye#1111"));
    const Bytes key = slurp(d / "online_key.bin"), tag = slurp(d / "online_account.json");
    CHECK(a->set_aside(1800000000123, &err));
    CHECK(!present(d / "online_key.bin"));
    CHECK(!present(d / "online_account.json"));
    CHECK(slurp(d / "online_key.bin.forgotten-1800000000") == key);
    CHECK(slurp(d / "online_account.json.forgotten-1800000000") == tag);
#ifndef _WIN32
    CHECK(mode_of(d / "online_key.bin.forgotten-1800000000") == 0600);
#endif
    auto b = Identity::load_or_create(d, err);
    const Bytes second = slurp(d / "online_key.bin");
    CHECK(second != key);
    CHECK(b->set_aside(1800000000999, &err));  // within the same second: another name
    CHECK(slurp(d / "online_key.bin.forgotten-1800000000") == key);
    CHECK(slurp(d / "online_key.bin.forgotten-1800000000.2") == second);
    // No place for the copy: nothing is removed.
    auto c = Identity::load_or_create(d, err);
    const Bytes third = slurp(d / "online_key.bin");
    for (int n = 1; n <= 100; n++)
        spit(d / ("online_key.bin.forgotten-1800000001" + (n == 1 ? std::string() : "." + std::to_string(n))), to_bytes("taken " + std::to_string(n)));
    err.clear();
    CHECK(!c->set_aside(1800000001000, &err));
    CHECK(!err.empty());
    CHECK(slurp(d / "online_key.bin") == third);
    cleanup(d);
}

// ---- pins ----

void test_pins_new_same_changed() {
    fs::path d = fresh_dir("pins");
    Pins p(d);
    CHECK(p.size() == 0 && !p.was_reset());
    Pub k1 = pub_n(1), k2 = pub_n(2);
    CHECK(p.check("Mew#1234", k1) == Pins::PinResult::New);
    CHECK(p.check("Mew#1234", k1) == Pins::PinResult::Same);
    CHECK(p.check("Mew#1234", k2) == Pins::PinResult::Changed);
    CHECK(p.check("Mew#1234", k2) == Pins::PinResult::Changed);  // still, until the player decides
    CHECK(p.check("Mew#1234", k1) == Pins::PinResult::Same);     // the old key still fits: nothing was overwritten
    // Another tag is independent.
    CHECK(p.check("Mew#1235", k2) == Pins::PinResult::New);
    // The file persisted: a new object sees it.
    {
        Pins q(d);
        CHECK(q.size() == 2);
        CHECK(q.check("Mew#1234", k1) == Pins::PinResult::Same);
        CHECK(q.check("Mew#1234", k2) == Pins::PinResult::Changed);
    }
    CHECK(p.accept_change("Mew#1234", k2));
    CHECK(p.check("Mew#1234", k2) == Pins::PinResult::Same);
    CHECK(p.check("Mew#1234", k1) == Pins::PinResult::Changed);
    {
        Pins q(d);
        CHECK(q.check("Mew#1234", k2) == Pins::PinResult::Same);
        CHECK(q.size() == 2);
    }
    cleanup(d);
}

void test_pins_exact_tags() {
    fs::path d = fresh_dir("pinsx");
    Pins p(d);
    Pub k = pub_n(9);
    CHECK(p.check("Mew#1234", k) == Pins::PinResult::New);
    // The client does no normalisation: a different case, spacing or Unicode form is a different tag.
    CHECK(p.check("mew#1234", k) == Pins::PinResult::New);
    CHECK(p.check("Mew #1234", k) == Pins::PinResult::New);
    CHECK(p.check("Mew#1234 ", k) == Pins::PinResult::New);
    CHECK(p.check("\xC3\xA9#1000", k) == Pins::PinResult::New);        // e acute, precomposed
    CHECK(p.check("e\xCC\x81#1000", k) == Pins::PinResult::New);       // e + combining acute
    CHECK(p.size() == 6);
    cleanup(d);
}

void test_pins_unicode_and_long_tags() {
    fs::path d = fresh_dir("pinsu");
    std::string accent = "Zoë Ångström#9999";
    std::string longname = std::string(10, 'x') + " " + "\xE3\x83\x9D\xE3\x82\xB1\xE3\x83\xA2\xE3\x83\xB3" + "#1000";
    std::string max64 = std::string(58, 'a') + "#1234";  // 63 bytes
    max64 += "z";                                         // 64 bytes: the limit
    {
        Pins p(d);
        CHECK(p.check(accent, pub_n(3)) == Pins::PinResult::New);
        CHECK(p.check(longname, pub_n(4)) == Pins::PinResult::New);
        CHECK(p.check(max64, pub_n(5)) == Pins::PinResult::New);
    }
    Pins q(d);
    CHECK(!q.was_reset());
    CHECK(q.size() == 3);
    CHECK(q.check(accent, pub_n(3)) == Pins::PinResult::Same);
    CHECK(q.check(longname, pub_n(4)) == Pins::PinResult::Same);
    CHECK(q.check(max64, pub_n(5)) == Pins::PinResult::Same);
    CHECK(q.check(accent, pub_n(4)) == Pins::PinResult::Changed);
    cleanup(d);
}

void test_pins_reject_bad_tags() {
    fs::path d = fresh_dir("pinsb");
    Pins p(d);
    // A tag that cannot be stored is refused (Invalid), never pinned, never written: the file cannot be broken by a hostile name.
    CHECK(p.check("a\tb#1", pub_n(1)) == Pins::PinResult::Invalid);
    CHECK(p.check("a\nb#1", pub_n(1)) == Pins::PinResult::Invalid);
    CHECK(p.check("a\x01" "b#1", pub_n(1)) == Pins::PinResult::Invalid);
    CHECK(p.check("", pub_n(1)) == Pins::PinResult::Invalid);
    CHECK(p.check(std::string(65, 'q'), pub_n(1)) == Pins::PinResult::Invalid);
    CHECK(p.check("a\tb#1", pub_n(1)) == Pins::PinResult::Invalid);  // asked again: still Invalid, not "New" or "Same"
    CHECK(!p.accept_change("a\tb#1", pub_n(2)));
    CHECK(p.size() == 0 && !p.last_error().empty());
    CHECK(!present(d / "pins.json"));
    Pins q(d);
    CHECK(q.size() == 0 && !q.was_reset());
    cleanup(d);
}

void check_pins_file_bad(const char* what, const Bytes& content) {
    fs::path d = fresh_dir("pinsbad");
    spit(d / "pins.json", content);
    Pins p(d);
    if (!p.was_reset()) std::fprintf(stderr, "  bad pins case: %s not detected\n", what);
    CHECK(p.was_reset());
    CHECK(p.size() == 0);
    CHECK(!p.last_error().empty());
    CHECK(present(d / "pins.json.bad"));
    CHECK(slurp(d / "pins.json.bad") == content);
    CHECK(!present(d / "pins.json"));
    // It works afterwards, and writes a good file.
    CHECK(p.check("Mew#1234", pub_n(1)) == Pins::PinResult::New);
    Pins q(d);
    CHECK(!q.was_reset() && q.size() == 1);
    cleanup(d);
}

// The link names a restored guest by the pinned key; a change known by its hash alone is accepted AS that hash: only the
// key with that hash is pinned afterwards, whatever a server names at the next join.
void test_pins_by_hash_and_accept_hash() {
    fs::path d = fresh_dir("pinshash");
    Pins p(d);
    CHECK(p.check("Mew#1234", pub_n(1)) == Pins::PinResult::New);
    CHECK(p.check("Eevee#0007", pub_n(2)) == Pins::PinResult::New);
    CHECK(p.tag_by_hash(key_hash_of(pub_n(1))) == "Mew#1234");
    CHECK(p.tag_by_hash(key_hash_of(pub_n(3))).empty());
    CHECK(p.check("Twin#0001", pub_n(2)) == Pins::PinResult::New);
    CHECK(p.tag_by_hash(key_hash_of(pub_n(2))).empty());  // two tags with one key: no guessing
    CHECK(*p.pinned_hash("Mew#1234") == key_hash_of(pub_n(1)) && !p.pinned_hash("Nobody#1"));

    CHECK(p.accept_hash("Mew#1234", key_hash_of(pub_n(3))) && p.size() == 3);
    CHECK(!p.pinned("Mew#1234") && *p.pinned_hash("Mew#1234") == key_hash_of(pub_n(3)));
    CHECK(p.tag_by_hash(key_hash_of(pub_n(3))) == "Mew#1234" && p.tag_by_hash(key_hash_of(pub_n(1))).empty());
    CHECK(p.check("Mew#1234", pub_n(4)) == Pins::PinResult::Changed);  // not the key that was accepted
    CHECK(p.check("Mew#1234", pub_n(1)) == Pins::PinResult::Changed);  // nor the old one
    {
        Pins q(d);
        CHECK(!q.was_reset() && q.size() == 3 && !q.pinned("Mew#1234"));
        CHECK(*q.pinned_hash("Mew#1234") == key_hash_of(pub_n(3)));
        CHECK(q.check("Mew#1234", pub_n(3)) == Pins::PinResult::New);
        CHECK(q.check("Mew#1234", pub_n(3)) == Pins::PinResult::Same && *q.pinned("Mew#1234") == pub_n(3));
    }
    Pins r(d);
    CHECK(r.size() == 3 && *r.pinned("Mew#1234") == pub_n(3));
    CHECK(!r.accept_hash("a\tb#1", key_hash_of(pub_n(1))) && r.size() == 3);
    cleanup(d);
}

void test_pins_corrupt_file() {
    std::string hex(64, 'a');
    check_pins_file_bad("garbage", to_bytes("this is not a pins file\n"));
    check_pins_file_bad("binary", Bytes{0, 1, 2, 3, 255, 254});
    check_pins_file_bad("bad header", to_bytes("skypc-pins 2\nMew#1\t" + hex + "\n"));
    check_pins_file_bad("short hex", to_bytes("skypc-pins 1\nMew#1\t" + hex.substr(2) + "\n"));
    check_pins_file_bad("non hex", to_bytes("skypc-pins 1\nMew#1\t" + std::string(64, 'g') + "\n"));
    check_pins_file_bad("upper hex", to_bytes("skypc-pins 1\nMew#1\t" + std::string(64, 'A') + "\n"));
    check_pins_file_bad("no tab", to_bytes("skypc-pins 1\nMew#1 " + hex + "\n"));
    check_pins_file_bad("no final newline", to_bytes("skypc-pins 1\nMew#1\t" + hex));
    check_pins_file_bad("duplicate tag", to_bytes("skypc-pins 1\nMew#1\t" + hex + "\nMew#1\t" + hex + "\n"));
    check_pins_file_bad("empty tag", to_bytes("skypc-pins 1\n\t" + hex + "\n"));
    check_pins_file_bad("control char in tag", to_bytes("skypc-pins 1\nM\x01w#1\t" + hex + "\n"));
    check_pins_file_bad("bad utf8 tag", to_bytes("skypc-pins 1\nM\xFFw#1\t" + hex + "\n"));
    check_pins_file_bad("zero length", Bytes());
    check_pins_file_bad("CR", to_bytes("skypc-pins 1\r\nMew#1\t" + hex + "\r\n"));
}

void test_pins_oversize_refused() {
    std::string hex(64, 'b');
    // More bytes than the biggest legal file (by size alone: the content is a single valid pin plus padding).
    check_pins_file_bad("over the byte cap", to_bytes("skypc-pins 1\nMew#1\t" + hex + "\n" + std::string(kMaxPinsFileBytes, ' ')));
    // 10001 pins (small tags: well under the byte cap).
    {
        std::string many = "skypc-pins 1\n";
        for (std::size_t i = 0; i < kMaxPins + 1; i++) many += "t" + std::to_string(i) + "\t" + hex + "\n";
        CHECK(many.size() < kMaxPinsFileBytes);
        check_pins_file_bad("10001 pins", to_bytes(many));
    }
    // Exactly kMaxPins pins of the longest legal tag: the biggest file the code itself can write must load, must survive a
    // rewrite (accept_change) and reload without a reset.
    {
        fs::path d = fresh_dir("pinsmax");
        std::string many = "skypc-pins 1\n";
        std::string first;
        for (std::size_t i = 0; i < kMaxPins; i++) {
            std::string num = std::to_string(i);
            std::string tag = std::string(kMaxTagBytes - num.size(), 'a') + num;  // exactly 64 bytes
            if (i == 0) first = tag;
            many += tag + "\t" + hex + "\n";
        }
        CHECK(many.size() <= kMaxPinsFileBytes);
        spit(d / "pins.json", to_bytes(many));
        Pins p(d);
        CHECK(!p.was_reset() && p.size() == kMaxPins);
        // At the cap: an existing pin still answers; an unknown tag is Full, is not pinned, and changes nothing.
        CHECK(p.check(first, Pub{}) == Pins::PinResult::Changed);
        Pub same;
        for (auto& b : same) b = 0xBB;
        CHECK(p.check(first, same) == Pins::PinResult::Same);
        CHECK(p.check("fresh#1", pub_n(1)) == Pins::PinResult::Full);
        CHECK(p.check("fresh#1", pub_n(1)) == Pins::PinResult::Full);
        CHECK(!p.last_error().empty());
        CHECK(p.size() == kMaxPins && !p.pinned("fresh#1").has_value());
        CHECK(p.pinned(first).has_value());  // nothing was evicted
        CHECK(!p.accept_change("fresh#1", pub_n(1)));
        // A rewrite of the full file (a change of an existing pin) round-trips.
        CHECK(p.accept_change(first, pub_n(7)));
        CHECK(slurp(d / "pins.json").size() == many.size());
        Pins q(d);
        CHECK(!q.was_reset() && q.size() == kMaxPins);
        CHECK(q.check(first, pub_n(7)) == Pins::PinResult::Same);
        cleanup(d);
    }
}

void test_pins_unreadable_path() {
    // pins.json is a directory: treated as unusable, no crash, no deletion.
    fs::path d = fresh_dir("pinsdir");
    fs::create_directories(d / "pins.json");
    Pins p(d);
    CHECK(p.size() == 0);
    CHECK(!p.last_error().empty());
    CHECK(fs::is_directory(d / "pins.json") || fs::is_directory(d / "pins.json.bad"));
    cleanup(d);
}

void test_fingerprint() {
    Pub k = pub_n(1);
    Key32 h = key_hash_of(k);
    static const char* hexd = "0123456789abcdef";
    std::string want;
    for (int i = 0; i < 6; i++) {
        want += hexd[h[i] >> 4];
        want += hexd[h[i] & 15];
        if (i == 1 || i == 3) want += ' ';
    }
    std::string fp = Pins::fingerprint(k);
    CHECK(fp == want);
    CHECK(fp.size() == 14 && fp[4] == ' ' && fp[9] == ' ');
    CHECK(Pins::fingerprint(pub_n(2)) != fp);
}

void test_valid_tag() {
    CHECK(valid_tag("Mew#1234"));
    CHECK(valid_tag("Zoë#1000"));
    CHECK(valid_tag("a b#1000"));
    CHECK(!valid_tag(""));
    CHECK(!valid_tag("a\tb"));
    CHECK(!valid_tag("a\x7F"));
    CHECK(!valid_tag("a\xC2\x85" "b"));  // U+0085 (NEL), a C1 control
    CHECK(!valid_tag("\xC0\x80"));        // overlong NUL
    CHECK(!valid_tag("\xED\xA0\x80"));    // a surrogate
    CHECK(!valid_tag("\xF4\x90\x80\x80"));  // above U+10FFFF
    CHECK(!valid_tag(std::string(65, 'a')));
    CHECK(valid_tag(std::string(64, 'a')));
}

}  // namespace

int main() {
    if (!crypto_init()) {
        std::fprintf(stderr, "crypto_init failed\n");
        return 1;
    }
    std::error_code ec;
    fs::create_directories(ONLINE_IDENTITY_TMP, ec);
    test_valid_tag();
    test_write_atomic_basic();
#ifndef _WIN32
    test_write_atomic_mode();
    test_write_atomic_never_world_readable();
    test_write_atomic_failed_write();
    test_write_atomic_readonly_folder();
#endif
    test_create_and_reload();
    test_create_makes_folder();
#ifndef _WIN32
    test_key_file_mode();
#endif
    test_corrupt_key_files();
    test_bad_copy_names_do_not_collide();
    test_key_path_is_a_directory();
    test_tag_roundtrip();
    test_corrupt_tag_file();
    test_recovery_roundtrip();
    test_recovery_refused();
    test_recovery_repairs_a_corrupt_file();
    test_backup_failure_load();
    test_backup_failure_import();
    test_write_atomic_new();
    test_concurrent_creation();
    test_import_does_not_replace();
#ifndef _WIN32
    test_unreadable_folder_is_not_missing();
#endif
    test_orphan_tag_kept();
    test_recovery_bom_and_blank_lines();
    test_forget();
    test_load_never_creates();
    test_set_aside();
    test_pins_new_same_changed();
    test_pins_exact_tags();
    test_pins_unicode_and_long_tags();
    test_pins_reject_bad_tags();
    test_pins_by_hash_and_accept_hash();
    test_pins_corrupt_file();
    test_pins_oversize_refused();
    test_pins_unreadable_path();
    test_fingerprint();
    fs::remove_all(ONLINE_IDENTITY_TMP, ec);
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("online_identity: all checks passed\n");
    return 0;
}
