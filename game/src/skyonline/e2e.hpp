// End-to-end layer between the players (docs/superpowers/specs/online-wire.md section 6): KEYX (guest to host), SESS (host to
// one guest) and APP (game packets both ways). The relay never sees any of it. Pure state machines: no sockets, no files, no
// threads; "now" comes from an injected Clock&, random bytes from an injected Rng& (tests drive both by hand). Nothing here
// throws or aborts on remote input: every receive-side failure is a status or an empty result. Never log what goes through
// here (X25519 secret, session key, plaintext).
//
// THE INVARIANT: a (session key, epoch, sender slot, counter) nonce is never used twice. It rests on four rules, each with a
// test in tests/test_online_e2e.cpp (and each mutation-checked):
//   1. A SESS is taken only for an epoch strictly above the current one, and the counter goes back to 0 only with a new epoch
//      (AppCore::set_session). The host makes a fresh random key for every epoch it starts.
//   2. The counter is persisted ahead of use. seal_app REFUSES (returns nullopt, counter untouched) a counter above the
//      stored mark, so a caller that forgets the persistence step loses packets instead of reusing a nonce. The caller loop:
//          if (e.needs_counter_mark()) { Blob b = e.save(); write_atomic(b); e.counter_mark_written(b.mark); }
//          auto pkt = e.seal_app(plain, slot);   // now it cannot refuse for this reason
//      save() always writes a mark at least as high as every counter used so far; restore continues from the stored mark.
//   3. State is restored all or nothing (magic, version, exact length, CRC32): anything else is refused (nullopt) and the
//      caller starts a new visit (a new GuestE2E, a new JOIN/RESUME with a new X25519 key pair, a new KEYX).
//   4. The host's epoch only moves up: rekey() uses max(own epoch, highest epoch it accepted from a guest) + 1, and refuses
//      (cannot_rekey) at 2^32 - 1.
//   5. The sender slot in the nonce is the sender's own and distinct: the host is slot 0 and only the host uses it
//      (GuestE2E::seal_app refuses slot 0, HostE2E::seal_app refuses any slot but 0). Two GUESTS sharing a slot cannot be
//      detected here: the caller must give each guest the slot the relay's WELCOME reported, and must check that PEER
//      messages are consistent (no two members share a slot) before it seals anything.
//
// What the caller must also know:
//   - After restore() the receive replay windows are empty: an authentic packet that was already seen (or a reflected copy of
//     our own packet) is accepted once more. The caller must not act on APP packets until a newer SESS has arrived.
//   - A Blob holds secrets (session key, X25519 secret): user-only file, deleted on a clean leave. A rolled-back blob (restored
//     from a backup or cloud sync) breaks the counter rule and cannot be detected: when in doubt the caller starts a new visit.
//   - A replayed KEYX burns an epoch and rekeys the room: rate-limit KEYX per slot. forget(slot) alone does not revoke a guest;
//     only a rekey() without that guest does. Pass no PEER key hash for a gone or kicked slot to on_keyx.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include "skyonline/crypto.hpp"
#include "skyonline/env.hpp"
#include "skyonline/wire.hpp"

namespace skyonline {

// Result of on_sess / on_keyx.
//   Taken:        the SESS was authentic and newer, the session changed / the KEYX was accepted and a SESS was made.
//   Ignored:      an authentic SESS whose epoch is not strictly newer (a replay or a restarted host): nothing changed.
//   Rejected:     malformed, wrong sender (key hash, pin, signature), sealed to another key, bad small-order key, slot 0 ...
//   CannotRekey:  (host only) the epoch is 2^32 - 1 and the next one would pass it: close the room and make a new one.
enum class Status { Taken, Ignored, Rejected, CannotRekey };

// Persisted state, all together. Layout (big endian): "SKE2" version(1) role(1: 1 guest, 2 host) epoch u32 has_session u8
// session key 32 counter mark u64 | guest: X25519 secret 32 | host: count u8 then count x (slot, key hash 32, X25519 key 32) |
// CRC32 (IEEE) of everything before it. It holds secrets: the caller writes it atomically into a user-only file and deletes it
// on a clean leave. `mark` is the counter mark inside `bytes`, for counter_mark_written.
struct Blob {
    Bytes bytes;
    std::uint64_t mark = 0;
};

// What the host knows about one guest (from its KEYX): for the SESS sealed to it.
struct GuestInfo {
    std::uint8_t slot = 0;
    Key32 key_hash{};  // SHA-256 of the guest's Ed25519 key (as PEER announced it)
    Key32 xpub{};      // the guest's X25519 key of this visit
};

constexpr std::size_t kKeyxLen = 1 + 32 + 32 + 64;
constexpr std::size_t kSessLen = 1 + 4 + 32 + 80 + 64;
constexpr std::size_t kAppOverhead = 1 + 4 + 8 + 16;                  // type, epoch, counter, tag
constexpr std::size_t kMaxAppPlain = kMaxBody - kAppOverhead;         // 1128
constexpr std::uint64_t kCounterAhead = 1024;                         // the mark runs this far ahead
constexpr std::uint64_t kRekeyAt = kMaxCounter - (std::uint64_t(1) << 20);  // host: rekey_needed() from this counter
constexpr std::uint32_t kMaxEpochJump = 1u << 16;                     // note_guest_epoch
constexpr std::uint64_t kSessWaitMs = 10000;                          // needs_rejoin
constexpr std::uint32_t kLastEpoch = 0xFFFFFFFFu;

// One APP packet from its parts (the layout and AEAD of section 6; also the test vector's). Empty only if `counter` is not in
// [1, 2^40) or the plaintext is over kMaxAppPlain.
Bytes app_packet(const std::array<std::uint8_t, 32>& key, std::uint8_t from_slot, std::uint32_t epoch, std::uint64_t counter,
                 const Bytes& plaintext);

// The part both roles share: session key, epoch, own counter and its persisted mark, replay windows per sender slot.
class AppCore {
public:
    AppCore() = default;
    AppCore(const AppCore&) = default;
    AppCore(AppCore&&) = default;
    AppCore& operator=(const AppCore&) = default;
    AppCore& operator=(AppCore&&) = default;
    ~AppCore();  // wipes the session key
    bool has_session() const { return has_session_; }
    std::uint32_t epoch() const { return epoch_; }
    std::uint64_t counter() const { return counter_; }  // the last counter used (0: none yet in this epoch)
    std::uint64_t mark() const { return mark_; }
    const std::array<std::uint8_t, 32>& key() const { return key_; }  // only for save()

    // New (key, epoch): counter and mark back to 0 and the replay windows cleared. The only place that does that; the callers
    // check that `epoch` is strictly above epoch() first.
    void set_session(const std::array<std::uint8_t, 32>& key, std::uint32_t epoch);
    // Restore (all fields checked by the caller): continues from the stored mark.
    void restore_session(const std::array<std::uint8_t, 32>& key, std::uint32_t epoch, std::uint64_t mark);

    // c is above the stored mark: the state must be saved with a higher mark before counter c is used.
    bool counter_mark_due(std::uint64_t c) const { return c > mark_; }
    // The mark a save writes now (and remembers it for mark_written): the stored one while the next counter is covered, else
    // next - 1 + 1024. Always at least every counter used so far.
    std::uint64_t prepare_save();
    // After the blob with `mark` is on disk. Only the mark of the last prepare_save() of the CURRENT session is believed
    // (anything else is ignored), so the in-memory mark never runs ahead of what the disk holds for this (key, epoch).
    void mark_written(std::uint64_t mark);
    // The next packet, or nullopt when no session, plaintext too long, counter at 2^40, or counter above the stored mark.
    std::optional<Bytes> seal(std::uint8_t my_slot, const Bytes& plaintext);
    std::optional<Bytes> open(std::uint8_t from_slot, const Bytes& body);
    // The last open() saw an APP of a newer epoch than ours (the host moved on and we missed its SESS).
    bool saw_future_epoch() const { return saw_future_; }
    void clear_future() { saw_future_ = false; }

private:
    struct Window {
        std::uint64_t top = 0;
        std::array<std::uint64_t, 16> bits{};  // 1024 counters, position = counter % 1024
        bool would_accept(std::uint64_t c) const;
        void commit(std::uint64_t c);
    };
    bool has_session_ = false;
    std::array<std::uint8_t, 32> key_{};
    std::uint32_t epoch_ = 0;
    std::uint64_t counter_ = 0;
    std::uint64_t mark_ = 0;
    std::uint64_t pending_mark_ = 0;
    bool pending_valid_ = false;
    std::uint64_t gen_ = 0;  // bumped by every set_session / restore_session
    std::uint64_t pending_gen_ = 0;
    bool my_slot_set_ = false;
    std::uint8_t my_slot_ = 0;
    bool saw_future_ = false;
    std::map<std::uint8_t, Window> windows_;
};

class GuestE2E {
public:
    // One instance per JOIN: a fresh X25519 pair from `rng` (never reused for another visit).
    explicit GuestE2E(Ed25519Keys identity, Rng& rng = system_rng(), Clock& clock = system_clock());
    GuestE2E(const GuestE2E&) = default;
    GuestE2E(GuestE2E&&) = default;
    GuestE2E& operator=(const GuestE2E&) = default;
    GuestE2E& operator=(GuestE2E&&) = default;
    ~GuestE2E();  // wipes the X25519 secret and the identity secret copy

    // The KEYX body (type 0x01, 129 bytes). The first call starts the ~10 s wait for a SESS (later calls, e.g. after a RESUME,
    // return the same bytes and do not restart it, so a silent host cannot keep the guest waiting forever).
    Bytes keyx();
    const std::array<std::uint8_t, 32>& x25519_public_key() const { return xpub_; }

    // A SESS body from the DELIVER of slot 0. `host_key_hash_from_peer` is slot 0's key hash from PEER, `pinned_host_key` the
    // Ed25519 key pinned for the host's tag (nullopt: none yet, trust on first use is the caller's decision). Order: length and
    // type, host key against the PEER hash (constant time) and the pin, signature, box, and only then the epoch rule: strictly
    // newer is Taken, otherwise Ignored (no change to the session; only the "stale" timer of needs_rejoin starts).
    Status on_sess(const Bytes& body, const Key32& host_key_hash_from_peer, const std::optional<Key32>& pinned_host_key);

    // nullopt: no session, too long (> 1128 bytes), the counter mark is not written yet (see the header comment), or
    // my_slot == 0 (the host's slot: the same nonce space as the host's).
    std::optional<Bytes> seal_app(const Bytes& plaintext, std::uint8_t my_slot);
    // `from_slot` is the slot the relay reported. nullopt for everything that is not an authentic, in-window packet of the
    // current epoch, and for packets claiming to come from our own slot.
    std::optional<Bytes> open_app(const Bytes& body, std::uint8_t from_slot);

    // About 10 s without a usable SESS: after the first KEYX with no session taken, or after a SESS of an epoch we do not take
    // (a restarted host) or an APP of a newer epoch we have no key for, with no successful open since; also at counter 2^40.
    bool needs_rejoin(std::uint64_t now_ms) const;

    bool has_session() const { return core_.has_session(); }
    std::uint32_t epoch() const { return core_.epoch(); }
    bool needs_counter_mark() const { return core_.counter_mark_due(core_.counter() + 1); }
    bool counter_mark_due(std::uint64_t c) const { return core_.counter_mark_due(c); }
    void counter_mark_written(std::uint64_t mark) { core_.mark_written(mark); }

    Blob save();
    // nullopt: wrong length, magic, version, role, checksum or inconsistent fields: the caller discards it and starts a new
    // visit. `identity` must be the key the visit was made with (it is not stored).
    static std::optional<GuestE2E> restore(const Blob& blob, Ed25519Keys identity, Rng& rng = system_rng(),
                                           Clock& clock = system_clock());

private:
    GuestE2E(Ed25519Keys identity, Rng* rng, Clock* clock) : id_(identity), rng_(rng), clock_(clock) {}
    Ed25519Keys id_;
    Rng* rng_;
    Clock* clock_;
    std::array<std::uint8_t, 32> xsec_{};
    std::array<std::uint8_t, 32> xpub_{};
    AppCore core_;
    bool keyx_sent_ = false;
    std::uint64_t keyx_ms_ = 0;
    bool stale_ = false;
    std::uint64_t stale_ms_ = 0;
};

class HostE2E {
public:
    // `last_epoch`: the highest epoch this host persisted before (0: none). The first rekey() is above it.
    explicit HostE2E(Ed25519Keys identity, std::uint32_t last_epoch = 0, Rng& rng = system_rng());
    HostE2E(const HostE2E&) = default;
    HostE2E(HostE2E&&) = default;
    HostE2E& operator=(const HostE2E&) = default;
    HostE2E& operator=(HostE2E&&) = default;
    ~HostE2E();  // wipes the identity secret copy

    // A KEYX body from slot `slot` (not 0). Checks length and type, SHA-256 of the guest's key against `guest_key_hash_from_peer`
    // (constant time) and `pinned_guest_key`, the signature, and that the X25519 key is usable (a small-order key is Rejected).
    // On success the guest is registered and the host starts a NEW epoch (new random key, epoch + 1) for every registered guest;
    // the returned body is the SESS for THIS guest, and the SESS of every other guest is waiting in take_other_sess(): send
    // them all. Empty result on failure: `status` (if given) says why (Rejected, or CannotRekey: close the room).
    Bytes on_keyx(const Bytes& body, std::uint8_t slot, const Key32& guest_key_hash_from_peer,
                  const std::optional<Key32>& pinned_guest_key, Status* status = nullptr);
    std::vector<std::pair<std::uint8_t, Bytes>> take_other_sess();

    // After any membership change or reconnect (a guest left or was kicked: leave it out of `guests`; PEER(joined) re-attach;
    // our own RESUME): a new random key, epoch + 1, SESS for each listed guest (slot, SESS body). The registered guests become
    // exactly `guests`. Empty (and nothing changed) at epoch 2^32 - 1. A guest whose X25519 key libsodium refuses is left out.
    std::vector<std::pair<std::uint8_t, Bytes>> rekey(const std::vector<GuestInfo>& guests);
    std::vector<GuestInfo> guests() const;  // the registered guests, by slot
    void forget(std::uint8_t slot) { guests_.erase(slot); }

    // The next epoch would pass 2^32 - 1: close the room and make a new one.
    bool cannot_rekey() const { return std::max(core_.epoch(), highest_) == kLastEpoch; }
    // The counter is near 2^40: rekey now.
    bool rekey_needed() const { return core_.counter() >= kRekeyAt; }

    // For the RECOVERY WINDOW before the host's first SESS after it lost its state: a guest's cleartext epoch (body[1..5] of an
    // APP body, unauthenticated). Taken only if at most 2^16 above a FIXED base, the higher of the last persisted epoch given to
    // the constructor and the epoch of a restored blob (or 0); never relative to epochs taken from guests, so a malicious guest
    // cannot climb in steps. Larger values are ignored. Returns the highest epoch accepted.
    std::uint32_t note_guest_epoch(std::uint32_t seen);
    std::uint32_t highest_epoch() const { return highest_; }

    // nullopt for my_slot != 0 (a guest's nonce space) as well as the usual reasons.
    std::optional<Bytes> seal_app(const Bytes& plaintext, std::uint8_t my_slot = 0);
    // nullopt for from_slot == 0 (the host never receives its own packets).
    std::optional<Bytes> open_app(const Bytes& body, std::uint8_t from_slot);

    bool has_session() const { return core_.has_session(); }
    std::uint32_t epoch() const { return core_.epoch(); }
    bool needs_counter_mark() const { return core_.counter_mark_due(core_.counter() + 1); }
    bool counter_mark_due(std::uint64_t c) const { return core_.counter_mark_due(c); }
    void counter_mark_written(std::uint64_t mark) { core_.mark_written(mark); }

    Blob save();
    // The restored host continues the stored (key, epoch) from the stored mark; rekey() on a resume anyway (section 6).
    static std::optional<HostE2E> restore(const Blob& blob, Ed25519Keys identity, Rng& rng = system_rng());

private:
    HostE2E(Ed25519Keys identity, Rng* rng) : id_(identity), rng_(rng) {}
    std::vector<std::pair<std::uint8_t, Bytes>> rekey_impl(std::map<std::uint8_t, GuestInfo> guests);
    Ed25519Keys id_;
    Rng* rng_;
    AppCore core_;
    std::uint64_t note_limit_ = kMaxEpochJump;  // fixed at construction/restore: max(persisted epoch, 0) + 2^16
    std::uint32_t highest_ = 0;  // highest epoch accepted from any source (own sessions, persisted, guests' APP headers)
    std::map<std::uint8_t, GuestInfo> guests_;
    std::vector<std::pair<std::uint8_t, Bytes>> other_sess_;
};

}  // namespace skyonline
