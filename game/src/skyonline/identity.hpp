// The player's identity on disk (wire doc section 1): the Ed25519 key file, the account tag, a recovery export, and the
// per-tag key pins (trust on first use). Nothing here touches the network or the clock; keys come from an Rng& so tests
// are deterministic. Never log what is in these files: the seed is the player's account.
//
// Files in the data folder `dir`:
//   online_key.bin       the identity. 45 bytes: "SKYPCKEY" (8) | version u8 (1) | seed (32) | CRC32 (IEEE, big endian) of
//                        the 41 bytes before it. The Ed25519 pair is derived from the seed. Written user-only (mode 0600;
//                        on Windows a DACL naming only the current user), atomically (temp file in the same folder, fsync,
//                        rename). A file that is the wrong size, has the wrong magic or version, or fails its CRC is
//                        NEVER overwritten or deleted: a copy is kept as online_key.bin.bad (or .bad.2, ...), the original
//                        stays where it is, and load_or_create fails with a readable message. The player decides (import a
//                        recovery file with replace_existing, or delete the file by hand).
//   online_account.json  the account tag, one line `tag=Name#1234` (not real JSON despite the name: the plan names it so,
//                        and Task 5's JSON module is not needed for one string). Public data, but written like the key.
//                        Missing: no tag yet. Corrupt (length, control characters, bad UTF-8, wrong shape): renamed to
//                        online_account.json.bad and treated as no tag (the server can tell the tag again).
//   pins.json            one line `skypc-pins 1`, then one line `tag<TAB>64 hex chars` per pinned tag (also not real JSON).
//
// Recovery export: a text block the player copies to a file,
//     SKYPC-RECOVERY-1
//     XXXXX-XXXXX-...   (RFC 4648 base32, groups of five, eight groups a line)
//     END
// carrying version 'v' (1) | seed (32) | tag length u8 | tag | the first 4 bytes of SHA-256("SKYPC-RECOVERY-1\0" | those
// bytes). It holds the secret seed: the UI says so. Import ignores case, spaces, hyphens and lines outside the markers and
// refuses a wrong checksum, unknown version, bad base32, or an invalid tag.
//
// One instance rule: the data folder belongs to one running copy of the game. The key file is nevertheless created with a
// no-replace write, so two copies starting on an empty folder end up with the same key (the loser loads the winner's file);
// everything else (tag file, pins, E2E blobs) is last writer wins and not meant to be shared between running copies.
//
// Threading: none of this is thread safe; the owner serialises calls. All of it may block on the disk (fsync): call it from
// the service thread or at start-up, not from a frame.
//
// Tags are compared byte for byte as the server returned them (Pins does no case folding or Unicode normalisation: the
// server is the authority of what a tag is, and a pin that matched "almost" would be a hole).
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "skyonline/crypto.hpp"
#include "skyonline/env.hpp"

namespace skyonline {

constexpr std::size_t kMaxTagBytes = 64;
constexpr std::size_t kMaxPins = 10000;  // a pin is never dropped: at this many, an unknown tag is answered Full
// The biggest legal pins file: the header, then kMaxPins lines of (64-byte tag, tab, 64 hex, newline). A bigger file is corrupt.
constexpr std::size_t kMaxPinsFileBytes = kMaxPins * (kMaxTagBytes + 1 + 64 + 1) + 16;

// A tag the client may store: 1..64 bytes, valid UTF-8, no control characters (C0, DEL, C1: this includes tab and newline).
bool valid_tag(const std::string& tag);

// Atomic file replace: writes `data` to a temp file in the same folder, flushes it to disk and renames it over `path`. With
// `user_only` the temp file is CREATED with mode 0600 (POSIX: open with O_CREAT|O_EXCL and mode 0600, before any byte is
// written; Windows: CreateFileW with an explicit DACL that grants only the current user), so a secret is never readable by
// others, not even for a moment. On failure the old file is untouched, the temp file is removed, and `error` (if given) says
// why. Creates no folders.
bool write_atomic(const std::filesystem::path& path, const Bytes& data, bool user_only, std::string* error = nullptr);

// The same, but never replaces: the file appears (complete, as in write_atomic) only if `path` did not exist. `existed` is set
// when it did, or appeared meanwhile (another copy of the game won the race); the return value is then false and the caller
// loads that file. POSIX: link() (renameat2 RENAME_NOREPLACE where hard links are missing); Windows: MoveFileExW without
// MOVEFILE_REPLACE_EXISTING (untested, like the rest of the Windows branch).
bool write_atomic_new(const std::filesystem::path& path, const Bytes& data, bool user_only, bool& existed, std::string* error = nullptr);

// Reads a whole file (at most `max_bytes`; a bigger file fails). False on any error; `out` is emptied.
bool read_file(const std::filesystem::path& path, Bytes& out, std::size_t max_bytes, std::string* error = nullptr);

class Identity {
public:
    // Loads dir/online_key.bin, creating one (and `dir`) when the file is missing. nullopt with a readable `error` when the
    // file is corrupt (see above: kept, copied to .bad), unreadable, or a new one cannot be written.
    static std::optional<Identity> load_or_create(const std::filesystem::path& dir, std::string& error, Rng& rng = system_rng());
    // The same key, only if there is one: never creates a folder or a key.
    static std::optional<Identity> load(const std::filesystem::path& dir, std::string& error);

    const Ed25519Keys& keys() const { return keys_; }
    const std::filesystem::path& dir() const { return dir_; }

    // The tag the server assigned ("" if none yet). set_tag validates (valid_tag, or "" to clear) and writes
    // online_account.json atomically; false (and the old tag stays) when invalid or the write failed.
    std::string tag() const { return tag_; }
    bool set_tag(std::string tag, std::string* error = nullptr);

    // The recovery text block (see above). THIS TEXT IS THE ACCOUNT: anyone who holds it can become this player. Never log it,
    // put it in a bug report, a screenshot or a save; the UI shows it once and tells the player to keep it private. The key pins
    // are NOT part of it: after a recovery every friend's key is pinned again as New (the warning for a swapped key is lost
    // once, never silently turned into a wrong answer).
    Bytes export_recovery() const;
    // Parses a recovery block and writes it as dir/online_key.bin (and the tag it carries, if any). Refuses when `dir` already
    // has a key file, unless `replace_existing` (the recovery path for a corrupt file; the old file, valid or not, is first
    // copied to online_key.bin.bad; if that copy cannot be kept the old key is left alone and the import fails). Without
    // `replace_existing` the key file is created with a no-replace write, so a key that appeared meanwhile is never overwritten.
    // nullopt with `error` on a bad block or a failed write; nothing is changed then. On success `error` may still hold a
    // warning (the key is in place but its account tag could not be saved); the old tag file, if any, is moved to .bad.
    static std::optional<Identity> import_recovery(const Bytes& text, const std::filesystem::path& dir, std::string& error,
                                                   bool replace_existing = false);

    // Deletes online_key.bin and online_account.json (after DELETE /v1/me succeeded) and wipes the keys held here. The object
    // must not be used afterwards. False when a file could not be removed (a leftover key file is reported in `error`).
    bool forget(std::string* error = nullptr);
    // "Forget this account": copies online_key.bin and online_account.json to <name>.forgotten-<unix seconds> (.2, .3, ...
    // if that name holds something else), then does what forget() does. The key is never lost: the server's refusal that
    // leads there can also come from a wrong server address or signing name. False, with nothing removed, when a copy
    // cannot be written.
    bool set_aside(std::uint64_t now_ms, std::string* error = nullptr);

private:
    Identity() = default;
    static std::optional<Identity> from_seed(const std::array<std::uint8_t, 32>& seed, const std::filesystem::path& dir);
    static std::optional<Identity> open_key(const std::filesystem::path& dir, std::string& error);  // the file is there

    std::filesystem::path dir_;
    Ed25519Keys keys_;
    std::string tag_;
};

// Key pins: trust on first use of the Ed25519 key per tag (wire doc section 1). A tag whose key changed is `Changed` until the
// player decides: check() never overwrites a pin, only accept_change() does. A corrupt, oversize or unreadable pins file is
// renamed pins.json.bad and treated as empty (so every tag is pinned again as New: a warning is lost, never a crash; the UI must
// tell the player when was_reset() is true). Thread safe: one instance is shared by the service's threads and the game thread's
// relay link (two instances on one file would lose each other's writes).
class Pins {
public:
    // New: pinned now. Same: matches the pin. Changed: another key is pinned: refuse the tag's room joins until the player
    // decides. Full: 10000 tags are pinned and this one is unknown: NOT pinned, refuse the join (pins are never evicted: a
    // hostile server could otherwise push a friend's pin out with invented tags and then present a new key). Invalid: the tag
    // is not storable (valid_tag): refuse it. Callers (Tasks 6/8/10) pin only for an actual join or accepted friend, not for
    // every tag a listing shows, and must show was_reset() and last_error() to the player.
    enum class PinResult { New, Same, Changed, Full, Invalid };

    // Loads dir/pins.json (a missing file is an empty set).
    explicit Pins(std::filesystem::path dir);

    // New: the tag was unknown; it is pinned now and the file rewritten atomically (if that fails the pin still holds in memory
    // and last_error() says so). Same: the key matches. Changed: another key is pinned: nothing is stored. Full, Invalid: see
    // PinResult; nothing is stored and last_error() says why.
    PinResult check(const std::string& tag, const std::array<std::uint8_t, 32>& ed_pub);
    // The player accepted the new key for this tag: replaces the pin (or adds it) and persists. False for an invalid tag, a new tag at the cap, or
    // when the write failed (the pin still changed in memory).
    bool accept_change(const std::string& tag, const std::array<std::uint8_t, 32>& ed_pub);

    std::optional<std::array<std::uint8_t, 32>> pinned(const std::string& tag) const;
    // The hash (key_hash_of) the tag is held to: of its pinned key, or the one the player accepted before the key was
    // seen (accept_hash). Nothing when the tag is unknown.
    std::optional<std::array<std::uint8_t, 32>> pinned_hash(const std::string& tag) const;
    // The tag held to this key hash, "" if none or more than one.
    std::string tag_by_hash(const std::array<std::uint8_t, 32>& key_hash) const;
    // The player accepted a change to a key known only by its hash: the pin is replaced by the hash, persisted, and check()
    // pins only the key that has it (any other is Changed). False as accept_change.
    bool accept_hash(const std::string& tag, const std::array<std::uint8_t, 32>& key_hash);
    std::size_t size() const {
        std::lock_guard<std::mutex> lk(m_);
        return order_.size();
    }
    // True if the file was bad when loaded (it has been renamed to .bad).
    bool was_reset() const { return was_reset_; }
    // The last load/persist problem ("" if none).
    std::string last_error() const {
        std::lock_guard<std::mutex> lk(m_);
        return error_;
    }

    // First 12 hex digits of SHA-256(pub) in groups of four, e.g. "1a2b 3c4d 5e6f": what the UI shows next to a tag.
    static std::string fingerprint(const std::array<std::uint8_t, 32>& pub);
    // The same from the key's hash (key_hash_of), for a key known by nothing else.
    static std::string fingerprint_of_hash(const std::array<std::uint8_t, 32>& key_hash);

private:
    bool persist();
    void put(const std::string& tag, const std::array<std::uint8_t, 32>& pub);

    mutable std::mutex m_;  // guards everything below but was_reset_ (set in the constructor only)
    std::filesystem::path path_;
    std::map<std::string, std::array<std::uint8_t, 32>> keys_;
    std::map<std::string, std::array<std::uint8_t, 32>> hashes_;  // key_hash_of(keys_[tag]): asked for every frame
    std::map<std::string, std::array<std::uint8_t, 32>> accepted_;  // tags held to a hash only (accept_hash); never in keys_
    std::vector<std::string> order_;  // insertion order, oldest first
    bool was_reset_ = false;
    std::string error_;
};

}  // namespace skyonline
