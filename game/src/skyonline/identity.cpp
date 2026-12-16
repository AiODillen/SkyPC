// See identity.hpp for the file formats and the rules.
#include "skyonline/identity.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>

#include "skyonline/wire.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace skyonline {

namespace fs = std::filesystem;

namespace {

constexpr char kKeyFile[] = "online_key.bin";
constexpr char kAccountFile[] = "online_account.json";
constexpr char kPinsFile[] = "pins.json";
constexpr char kKeyMagic[8] = {'S', 'K', 'Y', 'P', 'C', 'K', 'E', 'Y'};
constexpr std::uint8_t kKeyVersion = 1;
constexpr std::size_t kKeyFileLen = 8 + 1 + 32 + 4;
constexpr char kRecoveryHeader[] = "SKYPC-RECOVERY-1";
constexpr char kRecoveryDomain[] = "SKYPC-RECOVERY-1";  // plus a NUL byte, hashed with the payload
constexpr std::size_t kMaxRecoveryText = 16 * 1024;
constexpr std::size_t kMaxKeyFileRead = 1u << 20;
constexpr char kPinsHeader[] = "skypc-pins 1\n";

// Not optimised away (a plain memset before a destructor can be).
void wipe(void* p, std::size_t n) {
    volatile std::uint8_t* v = static_cast<volatile std::uint8_t*>(p);
    for (std::size_t i = 0; i < n; i++) v[i] = 0;
}

std::uint32_t crc32_ieee(const std::uint8_t* d, std::size_t n) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < n; i++) {
        crc ^= d[i];
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

void set_err(std::string* error, const std::string& msg) {
    if (error) *error = msg;
}

// A path with an ASCII suffix appended (".bad", ".tmp..."); works for non-ASCII folders on every platform because only the
// suffix is converted.
fs::path with_suffix(const fs::path& p, const std::string& suffix) {
    fs::path r = p;
    r.concat(suffix);
    return r;
}

// Missing only when the system says so (ENOENT / ENOTDIR). Any other stat failure (EACCES, EIO, ...) is Error: the caller must
// not treat a file it cannot see as absent (it would create a new key next to an unreadable one).
enum class Presence { Missing, Present, Error };
Presence probe(const fs::path& p) {
    std::error_code ec;
    fs::file_status st = fs::symlink_status(p, ec);
    if (ec) {
        return (ec == std::errc::no_such_file_or_directory || ec == std::errc::not_a_directory) ? Presence::Missing : Presence::Error;
    }
    return fs::exists(st) ? Presence::Present : Presence::Missing;
}
// Conservative: anything but "certainly missing" counts as there (used to pick free names).
bool path_exists(const fs::path& p) { return probe(p) != Presence::Missing; }

// ---- UTF-8 ----

bool utf8_valid_no_controls(const std::string& s) {
    std::size_t i = 0;
    while (i < s.size()) {
        std::uint8_t c = std::uint8_t(s[i]);
        std::uint32_t cp;
        std::size_t len;
        if (c < 0x80) {
            cp = c;
            len = 1;
        } else if (c >= 0xC2 && c <= 0xDF) {
            cp = c & 0x1F;
            len = 2;
        } else if (c >= 0xE0 && c <= 0xEF) {
            cp = c & 0x0F;
            len = 3;
        } else if (c >= 0xF0 && c <= 0xF4) {
            cp = c & 0x07;
            len = 4;
        } else {
            return false;
        }
        if (i + len > s.size()) return false;
        for (std::size_t k = 1; k < len; k++) {
            std::uint8_t cc = std::uint8_t(s[i + k]);
            if ((cc & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cc & 0x3F);
        }
        if ((len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000) || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp <= 0x9F)) return false;
        i += len;
    }
    return true;
}

// ---- unique ".bad" names ----

fs::path bad_name(const fs::path& p, int n, const std::string& suffix = ".bad") {
    return with_suffix(p, n == 1 ? suffix : suffix + "." + std::to_string(n));
}

// Moves a damaged file out of the way (never overwrites an earlier .bad). False if it could not be moved.
bool move_to_bad(const fs::path& p) {
    for (int n = 1; n <= 100; n++) {
        fs::path to = bad_name(p, n);
        if (path_exists(to)) continue;
        std::error_code ec;
        fs::rename(p, to, ec);
        return !ec;
    }
    return false;
}

// Keeps a copy of a damaged (or about-to-be-replaced, or forgotten) secret file as <name><suffix> (the same bytes are not
// copied twice). False if no
// copy exists afterwards (all 100 names taken by other content, or the write failed): the caller must not go on destroying the
// original or claim that a copy was kept.
bool keep_bad_copy(const fs::path& p, const Bytes& content, const std::string& suffix = ".bad") {
    for (int n = 1; n <= 100; n++) {
        fs::path to = bad_name(p, n, suffix);
        if (path_exists(to)) {
            Bytes have;
            if (read_file(to, have, kMaxKeyFileRead) && have == content) return true;
            continue;
        }
        return write_atomic(to, content, true);
    }
    return false;
}

// ---- base32 (RFC 4648, no padding) ----

const char kB32[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

std::string b32_encode(const Bytes& in) {
    std::string out;
    std::uint32_t acc = 0;
    int bits = 0;
    for (std::uint8_t b : in) {
        acc = (acc << 8) | b;
        bits += 8;
        while (bits >= 5) {
            out += kB32[(acc >> (bits - 5)) & 31];
            bits -= 5;
        }
    }
    if (bits > 0) out += kB32[(acc << (5 - bits)) & 31];
    return out;
}

// False for a bad character or for non-zero padding bits (so every text has exactly one decoding).
bool b32_decode(const std::string& in, Bytes& out) {
    out.clear();
    std::uint32_t acc = 0;
    int bits = 0;
    for (char ch : in) {
        const char* p = std::strchr(kB32, ch);
        if (ch == 0 || !p) return false;
        acc = (acc << 5) | std::uint32_t(p - kB32);
        bits += 5;
        if (bits >= 8) {
            out.push_back(std::uint8_t(acc >> (bits - 8)));
            bits -= 8;
        }
    }
    if (bits >= 5) return false;  // a whole character too many
    if (bits > 0 && (acc & ((1u << bits) - 1)) != 0) return false;
    return true;
}

Bytes recovery_check(const Bytes& payload) {
    Bytes m(kRecoveryDomain, kRecoveryDomain + sizeof(kRecoveryDomain));  // includes the NUL
    m.insert(m.end(), payload.begin(), payload.end());
    Bytes h = sha256(m);
    return Bytes(h.begin(), h.begin() + 4);
}

std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
    return s.substr(a, b - a);
}

#ifndef _WIN32
std::string errno_text(const char* what) { return std::string(what) + ": " + std::strerror(errno); }
#endif

std::atomic<unsigned> g_tmp_counter{0};

}  // namespace

bool valid_tag(const std::string& tag) { return !tag.empty() && tag.size() <= kMaxTagBytes && utf8_valid_no_controls(tag); }

// ---- write_atomic / read_file ----

#ifdef _WIN32

namespace {
// The Windows part is written against the Win32 documentation and has not been compiled or run by the author (no Windows
// machine in the loop at the time): review it on Windows before relying on it. The DACL names only the current user and is
// protected (the parent folder's inheritable entries, e.g. "Users: read", are not merged in).
std::string win_error(const char* what) { return std::string(what) + " failed (Win32 error " + std::to_string(GetLastError()) + ")"; }
}  // namespace

namespace {
bool write_impl(const fs::path& path, const Bytes& data, bool user_only, std::string* error, bool replace, bool* existed) {
    if (existed) *existed = false;
    fs::path tmp = with_suffix(path, ".tmp" + std::to_string(GetCurrentProcessId()) + "_" + std::to_string(g_tmp_counter++));

    SECURITY_ATTRIBUTES sa{};
    SECURITY_DESCRIPTOR sd;
    std::vector<BYTE> user_buf, acl_buf;
    SECURITY_ATTRIBUTES* sap = nullptr;
    if (user_only) {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
            set_err(error, win_error("OpenProcessToken"));
            return false;
        }
        DWORD need = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &need);
        user_buf.resize(need ? need : 1);
        bool ok = GetTokenInformation(token, TokenUser, user_buf.data(), DWORD(user_buf.size()), &need) != 0;
        CloseHandle(token);
        if (!ok) {
            set_err(error, win_error("GetTokenInformation"));
            return false;
        }
        PSID sid = reinterpret_cast<TOKEN_USER*>(user_buf.data())->User.Sid;
        DWORD acl_len = (sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) - sizeof(DWORD) + GetLengthSid(sid) + 3) & ~DWORD(3);
        acl_buf.resize(acl_len);
        PACL acl = reinterpret_cast<PACL>(acl_buf.data());
        if (!InitializeAcl(acl, acl_len, ACL_REVISION) || !AddAccessAllowedAce(acl, ACL_REVISION, FILE_ALL_ACCESS, sid) ||
            !InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION) || !SetSecurityDescriptorDacl(&sd, TRUE, acl, FALSE) ||
            !SetSecurityDescriptorControl(&sd, SE_DACL_PROTECTED, SE_DACL_PROTECTED)) {
            set_err(error, win_error("building the user-only ACL"));
            return false;
        }
        sa.nLength = sizeof sa;
        sa.lpSecurityDescriptor = &sd;
        sa.bInheritHandle = FALSE;
        sap = &sa;
    }

    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE | DELETE, 0, sap, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        set_err(error, win_error("creating the temporary file"));
        return false;
    }
    bool ok = true;
    std::size_t off = 0;
    while (ok && off < data.size()) {
        DWORD chunk = DWORD(std::min<std::size_t>(data.size() - off, 1u << 20)), wrote = 0;
        if (!WriteFile(h, data.data() + off, chunk, &wrote, nullptr) || wrote == 0) ok = false;
        off += wrote;
    }
    if (!ok) set_err(error, win_error("writing"));
    if (ok && !FlushFileBuffers(h)) {
        ok = false;
        set_err(error, win_error("flushing"));
    }
    CloseHandle(h);
    // Without MOVEFILE_REPLACE_EXISTING the move fails when the target exists: the create-if-absent primitive.
    if (ok && !MoveFileExW(tmp.c_str(), path.c_str(), (replace ? MOVEFILE_REPLACE_EXISTING : 0) | MOVEFILE_WRITE_THROUGH)) {
        ok = false;
        DWORD e = GetLastError();
        if (!replace && (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS)) {
            if (existed) *existed = true;
            set_err(error, "the file already exists");
        } else {
            SetLastError(e);
            set_err(error, win_error("replacing the file"));
        }
    }
    if (!ok) DeleteFileW(tmp.c_str());
    return ok;
}
}  // namespace

#else

namespace {
bool write_impl(const fs::path& path, const Bytes& data, bool user_only, std::string* error, bool replace, bool* existed) {
    if (existed) *existed = false;
    int fd = -1;
    fs::path tmp;
    // The mode is given to open() itself (a chmod afterwards would leave a window), minus the umask for non-secret files.
    for (int attempt = 0; attempt < 16 && fd < 0; attempt++) {
        tmp = with_suffix(path, ".tmp" + std::to_string(getpid()) + "_" + std::to_string(g_tmp_counter++));
        fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, user_only ? 0600 : 0644);
        if (fd < 0 && errno != EEXIST) break;
    }
    if (fd < 0) {
        set_err(error, errno_text("cannot create the temporary file"));
        return false;
    }
    bool ok = true;
    std::size_t off = 0;
    while (ok && off < data.size()) {
        ssize_t w = ::write(fd, data.data() + off, data.size() - off);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) {
            ok = false;
            set_err(error, errno_text("cannot write"));
        } else {
            off += std::size_t(w);
        }
    }
    if (ok && ::fsync(fd) != 0) {
        ok = false;
        set_err(error, errno_text("cannot flush to disk"));
    }
    if (::close(fd) != 0 && ok) {
        ok = false;
        set_err(error, errno_text("cannot close"));
    }
    if (ok && replace && ::rename(tmp.c_str(), path.c_str()) != 0) {
        ok = false;
        set_err(error, errno_text("cannot replace the file"));
    }
    if (ok && !replace) {
        // Create-if-absent: link() publishes the finished file under its name or fails with EEXIST, never replacing (a plain
        // rename() would, and a reader must never see a half-written key either).
        int e = ::link(tmp.c_str(), path.c_str()) == 0 ? 0 : errno;
#ifdef __linux__
        if (e != 0 && e != EEXIST) {
            // Some file systems (FAT, some network shares) have no hard links: renameat2 can refuse to replace instead.
            e = ::syscall(SYS_renameat2, AT_FDCWD, tmp.c_str(), AT_FDCWD, path.c_str(), 1u /* RENAME_NOREPLACE */) == 0 ? 0 : errno;
        }
#endif
        if (e == EEXIST) {
            if (existed) *existed = true;
            set_err(error, "the file already exists");
            ok = false;
        } else if (e != 0) {
            errno = e;
            set_err(error, errno_text("cannot create the file"));
            ok = false;
        }
        ::unlink(tmp.c_str());  // after link() the temp name is a second name of the file; after a failure it is litter
        if (!ok) return false;
    }
    if (!ok) {
        ::unlink(tmp.c_str());
        return false;
    }
    // Make the rename itself durable (best effort).
    fs::path dir = path.parent_path();
    int dfd = ::open(dir.empty() ? "." : dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd >= 0) {
        ::fsync(dfd);
        ::close(dfd);
    }
    return true;
}
}  // namespace

#endif

bool write_atomic(const fs::path& path, const Bytes& data, bool user_only, std::string* error) {
    return write_impl(path, data, user_only, error, true, nullptr);
}

bool write_atomic_new(const fs::path& path, const Bytes& data, bool user_only, bool& existed, std::string* error) {
    return write_impl(path, data, user_only, error, false, &existed);
}

bool read_file(const fs::path& path, Bytes& out, std::size_t max_bytes, std::string* error) {
    out.clear();
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) {
        set_err(error, "not a regular file");
        return false;
    }
    std::uintmax_t size = fs::file_size(path, ec);
    if (ec || size > max_bytes) {
        set_err(error, ec ? "cannot get the file size" : "file is too big");
        return false;
    }
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        set_err(error, "cannot open the file");
        return false;
    }
    out.resize(std::size_t(size));
    if (size) f.read(reinterpret_cast<char*>(out.data()), std::streamsize(size));
    if (!f || std::size_t(f.gcount()) != out.size()) {
        out.clear();
        set_err(error, "cannot read the file");
        return false;
    }
    return true;
}

// ---- Identity ----

std::optional<Identity> Identity::from_seed(const std::array<std::uint8_t, 32>& seed, const fs::path& dir) {
    Identity id;
    id.dir_ = dir;
    id.keys_ = ed25519_from_seed(seed);
    return id;
}

namespace {

// Parses a key file image: the seed, or a reason.
bool parse_key_file(const Bytes& f, std::array<std::uint8_t, 32>& seed, std::string& why) {
    if (f.size() != kKeyFileLen) {
        why = f.empty() ? "it is empty" : "it has the wrong size";
        return false;
    }
    if (std::memcmp(f.data(), kKeyMagic, 8) != 0) {
        why = "it is not a key file";
        return false;
    }
    std::uint32_t want = (std::uint32_t(f[41]) << 24) | (std::uint32_t(f[42]) << 16) | (std::uint32_t(f[43]) << 8) | f[44];
    if (crc32_ieee(f.data(), 41) != want) {
        why = "its checksum does not match";
        return false;
    }
    if (f[8] != kKeyVersion) {
        why = "it was written by a newer version of the game";
        return false;
    }
    std::memcpy(seed.data(), f.data() + 9, 32);
    return true;
}

Bytes make_key_file(const std::array<std::uint8_t, 32>& seed) {
    Bytes f(kKeyMagic, kKeyMagic + 8);
    f.push_back(kKeyVersion);
    f.insert(f.end(), seed.begin(), seed.end());
    std::uint32_t crc = crc32_ieee(f.data(), f.size());
    for (int i = 0; i < 4; i++) f.push_back(std::uint8_t(crc >> (24 - 8 * i)));
    return f;
}

// Loads the tag file: "" if missing or bad (a bad one is moved aside).
std::string load_tag(const fs::path& dir) {
    fs::path p = dir / kAccountFile;
    if (!path_exists(p)) return "";
    Bytes b;
    std::string tag;
    bool good = read_file(p, b, 4096);
    if (good) {
        std::string s(b.begin(), b.end());
        good = s.size() > 5 && s.compare(0, 4, "tag=") == 0 && s.back() == '\n';
        if (good) {
            tag = s.substr(4, s.size() - 5);
            good = valid_tag(tag);  // also rejects a second line: it holds a newline
        }
    }
    if (!good) {
        move_to_bad(p);
        return "";
    }
    return tag;
}

}  // namespace

std::optional<Identity> Identity::open_key(const fs::path& dir, std::string& error) {
    const fs::path kp = dir / kKeyFile;
    Bytes f;
    std::string why;
    if (!read_file(kp, f, kMaxKeyFileRead, &why)) {
        error = std::string("The online key file (") + kKeyFile + ") cannot be read: " + why + ". It was left as it is.";
        return std::nullopt;
    }
    std::array<std::uint8_t, 32> seed{};
    if (!parse_key_file(f, seed, why)) {
        bool kept = keep_bad_copy(kp, f);
        error = std::string("The online key file (") + kKeyFile + ") is damaged: " + why + ". It was not changed, and " +
                (kept ? std::string("a copy was kept as ") + kKeyFile + ".bad" : std::string("a copy could not be kept (") + kKeyFile + ".bad names are taken or the folder is not writable)") +
                ". Import your recovery file, or delete the damaged file to start a new account (the old tag is lost).";
        return std::nullopt;
    }
#ifndef _WIN32
    struct stat st;
    if (::stat(kp.c_str(), &st) == 0 && (st.st_mode & 077)) ::chmod(kp.c_str(), 0600);
#endif
    auto id = from_seed(seed, dir);
    wipe(seed.data(), seed.size());
    if (id) id->tag_ = load_tag(dir);
    return id;
}

std::optional<Identity> Identity::load(const fs::path& dir, std::string& error) {
    error.clear();
    const Presence pres = probe(dir / kKeyFile);
    if (pres == Presence::Present) return open_key(dir, error);
    error = pres == Presence::Error ? std::string("The online key file (") + kKeyFile + ") cannot be looked at (a file system error)."
                                    : "There is no account key on this computer.";
    return std::nullopt;
}

std::optional<Identity> Identity::load_or_create(const fs::path& dir, std::string& error, Rng& rng) {
    error.clear();
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec && !fs::is_directory(dir)) {
        error = "Cannot create the data folder for the online key.";
        return std::nullopt;
    }
    fs::path kp = dir / kKeyFile;
    // Two instances on one folder (or a restart racing a slow one): creation never replaces. The loser of the race finds the
    // winner's file on its next lap and loads it, so both end up with the identity that is on disk.
    for (int lap = 0; lap < 4; lap++) {
        Presence pres = probe(kp);
        if (pres == Presence::Error) {
            error = std::string("The online key file (") + kKeyFile + ") cannot be looked at (a file system error). Nothing was changed.";
            return std::nullopt;
        }
        if (pres == Presence::Present) return open_key(dir, error);
        std::array<std::uint8_t, 32> seed{};
        rng.bytes(seed.data(), seed.size());
        std::string why;
        bool existed = false;
        Bytes f = make_key_file(seed);
        bool ok = write_atomic_new(kp, f, true, existed, &why);
        wipe(f.data(), f.size());
        if (!ok) {
            wipe(seed.data(), seed.size());
            if (existed) continue;  // someone else created it first: load theirs
            error = std::string("The online key file could not be written: ") + why;
            return std::nullopt;
        }
        auto id = from_seed(seed, dir);
        wipe(seed.data(), seed.size());
        // A tag file left from an earlier key is not this key's (kept aside, not deleted).
        if (path_exists(dir / kAccountFile)) move_to_bad(dir / kAccountFile);
        return id;
    }
    error = "The online key file keeps changing under us (another copy of the game?). Nothing was changed.";
    return std::nullopt;
}

bool Identity::set_tag(std::string tag, std::string* error) {
    fs::path p = dir_ / kAccountFile;
    if (tag.empty()) {
        std::error_code ec;
        fs::remove(p, ec);
        if (ec) {
            set_err(error, "cannot remove the account file");
            return false;
        }
        tag_.clear();
        return true;
    }
    if (!valid_tag(tag)) {
        set_err(error, "invalid tag");
        return false;
    }
    std::string text = "tag=" + tag + "\n";
    if (!write_atomic(p, Bytes(text.begin(), text.end()), true, error)) return false;
    tag_ = std::move(tag);
    return true;
}

Bytes Identity::export_recovery() const {
    Bytes payload;
    payload.push_back(1);
    payload.insert(payload.end(), keys_.secret.begin(), keys_.secret.begin() + 32);
    payload.push_back(std::uint8_t(tag_.size()));
    payload.insert(payload.end(), tag_.begin(), tag_.end());
    Bytes all = payload;
    Bytes check = recovery_check(payload);
    all.insert(all.end(), check.begin(), check.end());
    std::string b = b32_encode(all);
    std::string text = std::string(kRecoveryHeader) + "\n";
    for (std::size_t i = 0; i < b.size(); i += 5) {
        text += b.substr(i, 5);
        std::size_t group = i / 5;
        bool last = i + 5 >= b.size();
        text += (last || group % 8 == 7) ? '\n' : '-';
    }
    text += "END\n";
    wipe(payload.data(), payload.size());
    wipe(all.data(), all.size());
    wipe(b.data(), b.size());
    return Bytes(text.begin(), text.end());
}

std::optional<Identity> Identity::import_recovery(const Bytes& text, const fs::path& dir, std::string& error, bool replace_existing) {
    error.clear();
    if (text.empty() || text.size() > kMaxRecoveryText) {
        error = "This is not a recovery key block (empty or too long).";
        return std::nullopt;
    }
    // Lines between the header and END.
    std::string all(text.begin(), text.end());
    if (all.compare(0, 3, "\xEF\xBB\xBF") == 0) all.erase(0, 3);  // a UTF-8 byte order mark (a file saved by a Windows editor)
    std::string data;
    bool in = false, done = false, saw_other_version = false;
    std::size_t pos = 0;
    while (pos <= all.size() && !done) {
        std::size_t nl = all.find('\n', pos);
        std::string line = trim(all.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos));
        pos = nl == std::string::npos ? all.size() + 1 : nl + 1;
        if (!in) {
            if (line == kRecoveryHeader) in = true;
            else if (line.compare(0, 15, "SKYPC-RECOVERY-") == 0) saw_other_version = true;
        } else if (line == "END") {
            done = true;
        } else {
            data += line;
        }
    }
    if (!in) {
        error = saw_other_version ? "This recovery key was made by a newer version of the game."
                                  : "This is not a recovery key block (the SKYPC-RECOVERY-1 line is missing).";
        return std::nullopt;
    }
    if (!done) {
        error = "The recovery key block is incomplete (the END line is missing).";
        return std::nullopt;
    }
    std::string clean;
    for (char c : data) {
        if (c == ' ' || c == '-' || c == '\t') continue;
        if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
        clean += c;
    }
    Bytes bytes;
    if (!b32_decode(clean, bytes) || bytes.size() < 1 + 32 + 1 + 4) {
        error = "The recovery key block is damaged (it has characters that do not belong or is cut short).";
        return std::nullopt;
    }
    Bytes payload(bytes.begin(), bytes.end() - 4), check(bytes.end() - 4, bytes.end());
    Bytes want = recovery_check(payload);
    auto cleanup_secrets = [&] {
        wipe(bytes.data(), bytes.size());
        wipe(payload.data(), payload.size());
        wipe(clean.data(), clean.size());
        wipe(all.data(), all.size());
        wipe(data.data(), data.size());
    };
    if (!ct_equal(check.data(), want.data(), 4)) {
        cleanup_secrets();
        error = "The recovery key block does not pass its checksum: a character was changed or lost. Copy it again.";
        return std::nullopt;
    }
    if (payload[0] != 1 || payload.size() != std::size_t(34) + payload[33]) {
        cleanup_secrets();
        error = "The recovery key block has an unknown format.";
        return std::nullopt;
    }
    std::string tag(payload.begin() + 34, payload.end());
    if (!tag.empty() && !valid_tag(tag)) {
        cleanup_secrets();
        error = "The recovery key block holds an invalid account tag.";
        return std::nullopt;
    }
    std::array<std::uint8_t, 32> seed{};
    std::memcpy(seed.data(), payload.data() + 1, 32);
    cleanup_secrets();

    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec && !fs::is_directory(dir)) {
        wipe(seed.data(), seed.size());
        error = "Cannot create the data folder for the online key.";
        return std::nullopt;
    }
    fs::path kp = dir / kKeyFile;
    Presence pres = probe(kp);
    if (pres == Presence::Error) {
        wipe(seed.data(), seed.size());
        error = std::string("The online key file (") + kKeyFile + ") cannot be looked at (a file system error). Nothing was changed.";
        return std::nullopt;
    }
    bool replace = false;
    if (pres == Presence::Present) {
        if (!replace_existing) {
            wipe(seed.data(), seed.size());
            error = "There is already an online key in this folder; it was not replaced.";
            return std::nullopt;
        }
        Bytes old;
        std::string why;
        if (!read_file(kp, old, kMaxKeyFileRead, &why)) {
            wipe(seed.data(), seed.size());
            error = "The existing online key file cannot be read, so it cannot be backed up and was not replaced: " + why;
            return std::nullopt;
        }
        bool kept = keep_bad_copy(kp, old);
        wipe(old.data(), old.size());
        if (!kept) {
            wipe(seed.data(), seed.size());
            error = std::string("The existing online key file could not be backed up (as ") + kKeyFile +
                    ".bad), so it was not replaced. Free some space or remove old .bad files in the folder.";
            return std::nullopt;
        }
        replace = true;
    }
    Bytes f = make_key_file(seed);
    std::string why;
    bool existed = false;
    bool ok = replace ? write_atomic(kp, f, true, &why) : write_atomic_new(kp, f, true, existed, &why);
    wipe(f.data(), f.size());
    if (!ok) {
        wipe(seed.data(), seed.size());
        error = existed ? "An online key was created in this folder just now (another copy of the game?); it was not replaced."
                        : "The online key file could not be written: " + why;
        return std::nullopt;
    }
    auto id = from_seed(seed, dir);
    wipe(seed.data(), seed.size());
    // The tag file of whatever key was here before is not this key's (kept aside, not deleted).
    if (path_exists(dir / kAccountFile)) move_to_bad(dir / kAccountFile);
    if (id && !tag.empty()) {
        std::string why_tag;
        if (!id->set_tag(tag, &why_tag)) {
            // The key is in place and valid: hand it back, but say what did not work (the server can tell the tag again).
            error = "The key was restored, but its account tag could not be saved: " + why_tag;
        }
    }
    return id;
}

bool Identity::forget(std::string* error) {
    bool ok = true;
    std::error_code ec;
    fs::remove(dir_ / kKeyFile, ec);
    if (ec) {
        ok = false;
        set_err(error, "The key file could not be deleted.");
    }
    ec.clear();
    fs::remove(dir_ / kAccountFile, ec);
    if (ec && ok) {
        ok = false;
        set_err(error, "The account file could not be deleted.");
    }
    wipe(keys_.secret.data(), keys_.secret.size());
    wipe(keys_.pub.data(), keys_.pub.size());
    tag_.clear();
    return ok;
}

bool Identity::set_aside(std::uint64_t now_ms, std::string* error) {
    const std::string suffix = ".forgotten-" + std::to_string(now_ms / 1000);
    for (const char* name : {kKeyFile, kAccountFile}) {
        const fs::path p = dir_ / name;
        if (!path_exists(p)) continue;
        Bytes content;
        const bool kept = read_file(p, content, kMaxKeyFileRead) && keep_bad_copy(p, content, suffix);
        wipe(content.data(), content.size());
        if (!kept) {
            set_err(error, std::string(name) + " could not be set aside, so the account was not forgotten.");
            return false;
        }
    }
    return forget(error);
}

// ---- Pins ----

namespace {

const char kHexDigits[] = "0123456789abcdef";

std::string hex_of(const std::uint8_t* p, std::size_t n) {
    std::string s;
    for (std::size_t i = 0; i < n; i++) {
        s += kHexDigits[p[i] >> 4];
        s += kHexDigits[p[i] & 15];
    }
    return s;
}

bool unhex32(const std::string& s, std::array<std::uint8_t, 32>& out) {
    if (s.size() != 64) return false;
    for (std::size_t i = 0; i < 32; i++) {
        int v[2];
        for (int k = 0; k < 2; k++) {
            char c = s[2 * i + k];
            if (c >= '0' && c <= '9') v[k] = c - '0';
            else if (c >= 'a' && c <= 'f') v[k] = c - 'a' + 10;
            else return false;
        }
        out[i] = std::uint8_t(v[0] * 16 + v[1]);
    }
    return true;
}

}  // namespace

Pins::Pins(fs::path dir) : path_(dir / kPinsFile) {
    if (!path_exists(path_)) return;
    std::string why;
    Bytes b;
    bool good = read_file(path_, b, kMaxPinsFileBytes, &why);
    if (good) {
        std::string s(b.begin(), b.end());
        good = false;
        if (s.size() < sizeof(kPinsHeader) - 1 || s.compare(0, sizeof(kPinsHeader) - 1, kPinsHeader) != 0) {
            why = "unknown header";
        } else if (s.back() != '\n') {
            why = "cut short";
        } else {
            good = true;
            std::size_t pos = sizeof(kPinsHeader) - 1;
            while (good && pos < s.size()) {
                std::size_t nl = s.find('\n', pos);
                std::string line = s.substr(pos, nl - pos);
                pos = nl + 1;
                std::size_t tab = line.find('\t');
                std::array<std::uint8_t, 32> key;
                std::string tag = tab == std::string::npos ? "" : line.substr(0, tab);
                std::string value = tab == std::string::npos ? "" : line.substr(tab + 1);
                const bool by_hash = !value.empty() && value[0] == '#';  // an accepted key hash, its key not seen yet
                if (by_hash) value.erase(0, 1);
                if (tab == std::string::npos || !valid_tag(tag) || !unhex32(value, key)) {
                    good = false;
                    why = "a line is not valid";
                } else if (keys_.count(tag) || accepted_.count(tag)) {
                    good = false;
                    why = "a tag appears twice";
                } else if (order_.size() >= kMaxPins) {
                    good = false;
                    why = "too many pins";
                } else {
                    (by_hash ? accepted_ : keys_)[tag] = key;
                    if (!by_hash) hashes_[tag] = key_hash_of(key);
                    order_.push_back(tag);
                }
            }
        }
    }
    if (!good) {
        accepted_.clear();
        keys_.clear();
        hashes_.clear();
        order_.clear();
        was_reset_ = true;
        bool moved = move_to_bad(path_);
        error_ = "The saved key pins could not be used (" + why + "); " +
                 (moved ? std::string("the file was kept as pins.json.bad and the pins start empty.") : std::string("the pins start empty."));
    }
}

void Pins::put(const std::string& tag, const std::array<std::uint8_t, 32>& pub) {
    hashes_[tag] = key_hash_of(pub);
    auto it = keys_.find(tag);
    if (it != keys_.end()) {
        it->second = pub;
        return;
    }
    keys_[tag] = pub;
    if (!accepted_.erase(tag)) order_.push_back(tag);
}

bool Pins::persist() {
    std::string text = kPinsHeader;
    for (const std::string& tag : order_) {
        const auto held = accepted_.find(tag);
        text += tag + "\t" + (held != accepted_.end() ? "#" + hex_of(held->second.data(), 32) : hex_of(keys_[tag].data(), 32)) + "\n";
    }
    std::error_code ec;
    fs::create_directories(path_.parent_path(), ec);
    std::string why;
    if (!write_atomic(path_, Bytes(text.begin(), text.end()), true, &why)) {
        error_ = "The key pins could not be saved: " + why;
        return false;
    }
    error_.clear();
    return true;
}

Pins::PinResult Pins::check(const std::string& tag, const std::array<std::uint8_t, 32>& ed_pub) {
    std::lock_guard<std::mutex> lk(m_);
    if (!valid_tag(tag)) {
        error_ = "The server sent a tag that cannot be pinned.";
        return PinResult::Invalid;
    }
    auto it = keys_.find(tag);
    if (it == keys_.end()) {
        if (const auto held = accepted_.find(tag); held != accepted_.end()) {
            if (key_hash_of(ed_pub) != held->second) return PinResult::Changed;
            put(tag, ed_pub);
            persist();
            return PinResult::New;
        }
        if (order_.size() >= kMaxPins) {
            error_ = "Too many pinned tags: this tag was not pinned.";
            return PinResult::Full;
        }
        put(tag, ed_pub);
        persist();
        return PinResult::New;
    }
    return ct_equal(it->second.data(), ed_pub.data(), 32) ? PinResult::Same : PinResult::Changed;
}

bool Pins::accept_change(const std::string& tag, const std::array<std::uint8_t, 32>& ed_pub) {
    std::lock_guard<std::mutex> lk(m_);
    if (!valid_tag(tag)) return false;
    if (!keys_.count(tag) && !accepted_.count(tag) && order_.size() >= kMaxPins) {
        error_ = "Too many pinned tags: this tag was not pinned.";
        return false;
    }
    put(tag, ed_pub);
    return persist();
}

bool Pins::accept_hash(const std::string& tag, const std::array<std::uint8_t, 32>& key_hash) {
    std::lock_guard<std::mutex> lk(m_);
    if (!valid_tag(tag)) return false;
    const bool known = keys_.count(tag) || accepted_.count(tag);
    if (!known && order_.size() >= kMaxPins) {
        error_ = "Too many pinned tags: this tag was not pinned.";
        return false;
    }
    keys_.erase(tag);
    hashes_.erase(tag);
    accepted_[tag] = key_hash;
    if (!known) order_.push_back(tag);
    return persist();
}

std::optional<std::array<std::uint8_t, 32>> Pins::pinned_hash(const std::string& tag) const {
    std::lock_guard<std::mutex> lk(m_);
    if (const auto it = hashes_.find(tag); it != hashes_.end()) return it->second;
    if (const auto it = accepted_.find(tag); it != accepted_.end()) return it->second;
    return std::nullopt;
}

std::string Pins::tag_by_hash(const std::array<std::uint8_t, 32>& key_hash) const {
    std::lock_guard<std::mutex> lk(m_);
    std::string found;
    std::size_t matches = 0;
    for (const auto& [tag, hash] : hashes_)
        if (hash == key_hash) found = tag, ++matches;
    for (const auto& [tag, hash] : accepted_)
        if (hash == key_hash) found = tag, ++matches;
    return matches == 1 ? found : std::string();
}

std::optional<std::array<std::uint8_t, 32>> Pins::pinned(const std::string& tag) const {
    std::lock_guard<std::mutex> lk(m_);
    auto it = keys_.find(tag);
    if (it == keys_.end()) return std::nullopt;
    return it->second;
}

std::string Pins::fingerprint(const std::array<std::uint8_t, 32>& pub) { return fingerprint_of_hash(key_hash_of(pub)); }

std::string Pins::fingerprint_of_hash(const std::array<std::uint8_t, 32>& h) {
    std::string hex = hex_of(h.data(), 6);
    return hex.substr(0, 4) + " " + hex.substr(4, 4) + " " + hex.substr(8, 4);
}

}  // namespace skyonline
