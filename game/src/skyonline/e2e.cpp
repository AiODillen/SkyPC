#include "skyonline/e2e.hpp"

#include <algorithm>
#include <cstring>

#include <sodium.h>

namespace skyonline {

namespace {

constexpr std::uint8_t kTypeKeyx = 0x01, kTypeSess = 0x02, kTypeApp = 0x03;
constexpr std::size_t kGuestBlobLen = 4 + 1 + 1 + 4 + 1 + 32 + 8 + 32 + 4;
constexpr std::size_t kHostBlobFixed = 4 + 1 + 1 + 4 + 1 + 32 + 8 + 1 + 4;
constexpr std::size_t kGuestRecLen = 1 + 32 + 32;
constexpr std::size_t kMaxGuests = 16;
constexpr std::uint8_t kRoleGuest = 1, kRoleHost = 2;
constexpr std::uint8_t kMagic[4] = {'S', 'K', 'E', '2'};
constexpr std::uint8_t kBlobVersion = 1;

const Bytes kKeyxDomain = {'S', 'K', 'Y', 'P', 'C', '-', 'E', '2', 'E', '-', 'K', 'E', 'Y', 'X', 0};
const Bytes kSessDomain = {'S', 'K', 'Y', 'P', 'C', '-', 'E', '2', 'E', '-', 'S', 'E', 'S', 'S', 0};

void put32(Bytes& b, std::uint32_t v) {
    for (int i = 3; i >= 0; i--) b.push_back(std::uint8_t(v >> (8 * i)));
}
void put64(Bytes& b, std::uint64_t v) {
    for (int i = 7; i >= 0; i--) b.push_back(std::uint8_t(v >> (8 * i)));
}
std::uint32_t get32(const std::uint8_t* p) {
    return std::uint32_t(p[0]) << 24 | std::uint32_t(p[1]) << 16 | std::uint32_t(p[2]) << 8 | p[3];
}
std::uint64_t get64(const std::uint8_t* p) { return std::uint64_t(get32(p)) << 32 | get32(p + 4); }
template <std::size_t N>
void put_arr(Bytes& b, const std::array<std::uint8_t, N>& a) {
    b.insert(b.end(), a.begin(), a.end());
}
template <std::size_t N>
std::array<std::uint8_t, N> get_arr(const std::uint8_t* p) {
    std::array<std::uint8_t, N> a;
    std::memcpy(a.data(), p, N);
    return a;
}

// CRC-32 (IEEE 802.3), a checksum against torn or damaged files, not a security primitive.
std::uint32_t crc32(const std::uint8_t* p, std::size_t n) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

void put_header(Bytes& b, std::uint8_t role, const AppCore& core, std::uint64_t mark, const std::array<std::uint8_t, 32>& key) {
    b.insert(b.end(), kMagic, kMagic + 4);
    b.push_back(kBlobVersion);
    b.push_back(role);
    put32(b, core.epoch());
    b.push_back(core.has_session() ? 1 : 0);
    put_arr(b, key);
    put64(b, mark);
}
void seal_crc(Bytes& b) { put32(b, crc32(b.data(), b.size())); }

// The common head of both blobs, checked: magic, version, role, flags, CRC. `len` is the exact expected length.
struct Head {
    std::uint32_t epoch = 0;
    bool has_session = false;
    std::array<std::uint8_t, 32> key{};
    std::uint64_t mark = 0;
};
bool read_head(const Bytes& b, std::uint8_t role, Head& h) {
    if (b.size() < 4 + 1 + 1 + 4 + 1 + 32 + 8 + 4) return false;
    if (std::memcmp(b.data(), kMagic, 4) != 0 || b[4] != kBlobVersion || b[5] != role) return false;
    if (crc32(b.data(), b.size() - 4) != get32(b.data() + b.size() - 4)) return false;
    h.epoch = get32(&b[6]);
    if (b[10] > 1) return false;
    h.has_session = b[10] == 1;
    h.key = get_arr<32>(&b[11]);
    h.mark = get64(&b[43]);
    // A session needs an epoch >= 1; no session means no epoch, no key, no counter.
    if (h.has_session != (h.epoch >= 1)) return false;
    if (!h.has_session && h.mark != 0) return false;
    return true;
}

Bytes app_nonce_ad(std::uint8_t from, std::uint32_t epoch, std::uint64_t counter, std::array<std::uint8_t, 24>& nonce) {
    nonce.fill(0);
    nonce[0] = from;
    for (int i = 0; i < 4; i++) nonce[1 + i] = std::uint8_t(epoch >> (24 - 8 * i));
    for (int i = 0; i < 8; i++) nonce[16 + i] = std::uint8_t(counter >> (56 - 8 * i));
    Bytes ad = {0x01, kTypeApp, from};
    put32(ad, epoch);
    put64(ad, counter);
    return ad;
}

}  // namespace

Bytes app_packet(const std::array<std::uint8_t, 32>& key, std::uint8_t from_slot, std::uint32_t epoch, std::uint64_t counter,
                 const Bytes& plaintext) {
    if (counter < 1 || counter >= kMaxCounter || plaintext.size() > kMaxAppPlain) return {};
    std::array<std::uint8_t, 24> nonce;
    const Bytes ad = app_nonce_ad(from_slot, epoch, counter, nonce);
    Bytes out = {kTypeApp};
    put32(out, epoch);
    put64(out, counter);
    const Bytes ct = aead_seal(key, nonce, ad, plaintext);
    out.insert(out.end(), ct.begin(), ct.end());
    return out;
}

// ---- AppCore ----

AppCore::~AppCore() { sodium_memzero(key_.data(), key_.size()); }

bool AppCore::Window::would_accept(std::uint64_t c) const {
    if (c < 1 || c >= kMaxCounter) return false;
    if (c > top) return true;
    if (top - c >= 1024) return false;
    return ((bits[(c % 1024) / 64] >> (c % 64)) & 1) == 0;
}

void AppCore::Window::commit(std::uint64_t c) {
    auto set = [&](std::uint64_t x, bool on) {
        const std::uint64_t m = std::uint64_t(1) << (x % 64);
        if (on) bits[(x % 1024) / 64] |= m;
        else bits[(x % 1024) / 64] &= ~m;
    };
    if (c > top) {
        if (c - top >= 1024) bits.fill(0);
        else
            for (std::uint64_t x = top + 1; x < c; x++) set(x, false);
        top = c;
    }
    set(c, true);
}

void AppCore::set_session(const std::array<std::uint8_t, 32>& key, std::uint32_t epoch) {
    key_ = key;
    epoch_ = epoch;
    has_session_ = true;
    counter_ = 0;
    mark_ = 0;
    pending_valid_ = false;
    gen_++;
    my_slot_set_ = false;
    saw_future_ = false;
    windows_.clear();
}

void AppCore::restore_session(const std::array<std::uint8_t, 32>& key, std::uint32_t epoch, std::uint64_t mark) {
    set_session(key, epoch);
    // Continue from the stored mark: every counter that may have been sent before the crash is at or below it.
    counter_ = mark;
    mark_ = mark;
}

std::uint64_t AppCore::prepare_save() {
    // c = the next counter. When c is above the stored mark the written mark is c - 1 + 1024, else the stored one (which is
    // >= every counter used, since seal() never goes above it).
    const std::uint64_t c = counter_ + 1;
    std::uint64_t m = c > mark_ ? c - 1 + kCounterAhead : mark_;
    m = std::max(m, counter_);
    pending_mark_ = m;
    pending_gen_ = gen_;
    pending_valid_ = true;
    return m;
}

void AppCore::mark_written(std::uint64_t mark) {
    if (!pending_valid_ || pending_gen_ != gen_ || mark != pending_mark_) return;
    pending_valid_ = false;
    mark_ = std::max(mark_, mark);
}

std::optional<Bytes> AppCore::seal(std::uint8_t my_slot, const Bytes& plaintext) {
    if (!has_session_ || plaintext.size() > kMaxAppPlain) return std::nullopt;
    if (my_slot_set_ && my_slot != my_slot_) return std::nullopt;
    const std::uint64_t c = counter_ + 1;
    if (c >= kMaxCounter) return std::nullopt;
    if (counter_mark_due(c)) return std::nullopt;  // the mark must be on disk before counter c is used
    my_slot_ = my_slot;
    my_slot_set_ = true;
    counter_ = c;  // consumed before the packet exists: never handed out twice
    Bytes pkt = app_packet(key_, my_slot, epoch_, c, plaintext);
    if (pkt.empty()) return std::nullopt;
    return pkt;
}

std::optional<Bytes> AppCore::open(std::uint8_t from_slot, const Bytes& body) {
    if (body.size() < kAppOverhead || body.size() > kMaxBody || body[0] != kTypeApp) return std::nullopt;
    const std::uint32_t epoch = get32(&body[1]);
    const std::uint64_t ctr = get64(&body[5]);
    if (epoch > epoch_) saw_future_ = true;  // the host moved on and we hold no key for it
    if (!has_session_ || epoch != epoch_) return std::nullopt;
    if (my_slot_set_ && from_slot == my_slot_) return std::nullopt;  // our own packet reflected back
    if (ctr < 1 || ctr >= kMaxCounter) return std::nullopt;
    auto it = windows_.find(from_slot);
    if (it != windows_.end() && !it->second.would_accept(ctr)) return std::nullopt;
    std::array<std::uint8_t, 24> nonce;
    const Bytes ad = app_nonce_ad(from_slot, epoch, ctr, nonce);
    Bytes plain;
    if (!aead_open(key_, nonce, ad, Bytes(body.begin() + 13, body.end()), plain)) return std::nullopt;
    windows_[from_slot].commit(ctr);  // only an authentic packet moves the window
    return plain;
}

// ---- GuestE2E ----

GuestE2E::GuestE2E(Ed25519Keys identity, Rng& rng, Clock& clock) : id_(identity), rng_(&rng), clock_(&clock) {
    rng_->bytes(xsec_.data(), xsec_.size());
    xpub_ = x25519_public(xsec_);
}

Bytes GuestE2E::keyx() {
    if (!keyx_sent_) {
        keyx_sent_ = true;
        keyx_ms_ = clock_->now_ms();
    }
    Bytes msg = kKeyxDomain;
    put_arr(msg, xpub_);
    const auto sig = ed25519_sign(id_, msg);
    Bytes out = {kTypeKeyx};
    put_arr(out, id_.pub);
    put_arr(out, xpub_);
    put_arr(out, sig);
    return out;
}

Status GuestE2E::on_sess(const Bytes& body, const Key32& host_key_hash_from_peer, const std::optional<Key32>& pinned_host_key) {
    if (body.size() != kSessLen || body[0] != kTypeSess) return Status::Rejected;
    const std::uint32_t epoch = get32(&body[1]);
    const Key32 host_pub = get_arr<32>(&body[5]);
    // The host is the key slot 0's PEER announced, and the key pinned for its tag.
    const Key32 hh = key_hash_of(host_pub);
    if (!ct_equal(hh.data(), host_key_hash_from_peer.data(), 32)) return Status::Rejected;
    if (pinned_host_key && !ct_equal(pinned_host_key->data(), host_pub.data(), 32)) return Status::Rejected;
    // Signature over the label, epoch, MY key hash, MY X25519 key and the sealed box: it binds the SESS to this visit.
    Bytes msg = kSessDomain;
    put32(msg, epoch);
    const Key32 my_kh = key_hash_of(id_.pub);
    put_arr(msg, my_kh);
    put_arr(msg, xpub_);
    msg.insert(msg.end(), body.begin() + 37, body.begin() + 117);
    if (!ed25519_verify(host_pub, msg, get_arr<64>(&body[117]))) return Status::Rejected;
    // Authentic and for me. Only a strictly newer epoch is taken: an equal or older one is a replay (or a restarted host) and
    // changes nothing, except that it starts the "no usable SESS" timer.
    if (epoch <= core_.epoch()) {
        if (!stale_) {
            stale_ = true;
            stale_ms_ = clock_->now_ms();
        }
        return Status::Ignored;
    }
    Bytes key;
    if (!open_seal(Bytes(body.begin() + 37, body.begin() + 117), xpub_, xsec_, key) || key.size() != 32) return Status::Rejected;
    core_.set_session(get_arr<32>(key.data()), epoch);
    stale_ = false;
    return Status::Taken;
}

GuestE2E::~GuestE2E() {
    sodium_memzero(xsec_.data(), xsec_.size());
    sodium_memzero(id_.secret.data(), id_.secret.size());
}

std::optional<Bytes> GuestE2E::seal_app(const Bytes& plaintext, std::uint8_t my_slot) {
    if (my_slot == 0) return std::nullopt;  // slot 0 is the host's: never share its nonce space
    return core_.seal(my_slot, plaintext);
}

std::optional<Bytes> GuestE2E::open_app(const Bytes& body, std::uint8_t from_slot) {
    core_.clear_future();
    auto r = core_.open(from_slot, body);
    if (r) stale_ = false;
    else if (core_.saw_future_epoch() && !stale_) {
        stale_ = true;
        stale_ms_ = clock_->now_ms();
    }
    return r;
}

bool GuestE2E::needs_rejoin(std::uint64_t now_ms) const {
    if (core_.counter() + 1 >= kMaxCounter) return true;  // the counters of this epoch are used up; only the host can rekey
    if (!core_.has_session() && keyx_sent_ && now_ms >= keyx_ms_ && now_ms - keyx_ms_ >= kSessWaitMs) return true;
    if (stale_ && now_ms >= stale_ms_ && now_ms - stale_ms_ >= kSessWaitMs) return true;
    return false;
}

Blob GuestE2E::save() {
    Blob b;
    b.mark = core_.has_session() ? core_.prepare_save() : 0;
    const std::array<std::uint8_t, 32> key = core_.has_session() ? core_.key() : std::array<std::uint8_t, 32>{};
    put_header(b.bytes, kRoleGuest, core_, b.mark, key);
    put_arr(b.bytes, xsec_);
    seal_crc(b.bytes);
    return b;
}

std::optional<GuestE2E> GuestE2E::restore(const Blob& blob, Ed25519Keys identity, Rng& rng, Clock& clock) {
    Head h;
    if (blob.bytes.size() != kGuestBlobLen || !read_head(blob.bytes, kRoleGuest, h)) return std::nullopt;
    GuestE2E g(identity, &rng, &clock);
    g.xsec_ = get_arr<32>(&blob.bytes[51]);
    g.xpub_ = x25519_public(g.xsec_);
    if (h.has_session) g.core_.restore_session(h.key, h.epoch, h.mark);
    return g;
}

// ---- HostE2E ----

HostE2E::HostE2E(Ed25519Keys identity, std::uint32_t last_epoch, Rng& rng)
    : id_(identity), rng_(&rng), note_limit_(std::uint64_t(last_epoch) + kMaxEpochJump), highest_(last_epoch) {}

HostE2E::~HostE2E() { sodium_memzero(id_.secret.data(), id_.secret.size()); }

std::vector<std::pair<std::uint8_t, Bytes>> HostE2E::rekey_impl(std::map<std::uint8_t, GuestInfo> guests) {
    std::vector<std::pair<std::uint8_t, Bytes>> out;
    if (cannot_rekey()) return out;
    // Above everything accepted so far (own session, persisted epoch, guests' epochs): never an epoch a guest may already hold.
    const std::uint32_t next = std::max(core_.epoch(), highest_) + 1;
    std::array<std::uint8_t, 32> key;
    rng_->bytes(key.data(), key.size());
    core_.set_session(key, next);
    highest_ = next;
    guests_.clear();
    const Bytes keyb(key.begin(), key.end());
    for (auto& [slot, gi] : guests) {
        if (slot == 0) continue;
        Bytes sealed = seal_box(keyb, gi.xpub);
        if (sealed.empty()) continue;  // a key libsodium refuses (small order): that guest gets nothing
        Bytes msg = kSessDomain;
        put32(msg, next);
        put_arr(msg, gi.key_hash);
        put_arr(msg, gi.xpub);
        msg.insert(msg.end(), sealed.begin(), sealed.end());
        const auto sig = ed25519_sign(id_, msg);
        Bytes body = {kTypeSess};
        put32(body, next);
        put_arr(body, id_.pub);
        body.insert(body.end(), sealed.begin(), sealed.end());
        put_arr(body, sig);
        guests_[slot] = gi;
        out.emplace_back(slot, std::move(body));
    }
    return out;
}

std::vector<std::pair<std::uint8_t, Bytes>> HostE2E::rekey(const std::vector<GuestInfo>& guests) {
    std::map<std::uint8_t, GuestInfo> m;
    for (const GuestInfo& g : guests) m[g.slot] = g;
    other_sess_.clear();
    return rekey_impl(std::move(m));
}

std::vector<GuestInfo> HostE2E::guests() const {
    std::vector<GuestInfo> v;
    for (const auto& [s, g] : guests_) v.push_back(g);
    return v;
}

Bytes HostE2E::on_keyx(const Bytes& body, std::uint8_t slot, const Key32& guest_key_hash_from_peer,
                       const std::optional<Key32>& pinned_guest_key, Status* status) {
    auto fail = [&](Status s) {
        if (status) *status = s;
        return Bytes{};
    };
    if (slot == 0 || body.size() != kKeyxLen || body[0] != kTypeKeyx) return fail(Status::Rejected);
    const Key32 ed = get_arr<32>(&body[1]);
    const Key32 xpub = get_arr<32>(&body[33]);
    const Key32 kh = key_hash_of(ed);
    if (!ct_equal(kh.data(), guest_key_hash_from_peer.data(), 32)) return fail(Status::Rejected);
    if (pinned_guest_key && !ct_equal(pinned_guest_key->data(), ed.data(), 32)) return fail(Status::Rejected);
    Bytes msg = kKeyxDomain;
    put_arr(msg, xpub);
    if (!ed25519_verify(ed, msg, get_arr<64>(&body[65]))) return fail(Status::Rejected);
    // The X25519 key must be one libsodium will seal to (the guest supplies it): refuse before anything changes.
    if (seal_box(Bytes(32, 0), xpub).empty()) return fail(Status::Rejected);
    if (cannot_rekey()) return fail(Status::CannotRekey);
    std::map<std::uint8_t, GuestInfo> all = guests_;
    all[slot] = GuestInfo{slot, kh, xpub};
    auto sess = rekey_impl(std::move(all));
    other_sess_.clear();
    Bytes mine;
    for (auto& [s, b] : sess) {
        if (s == slot) mine = std::move(b);
        else other_sess_.emplace_back(s, std::move(b));
    }
    if (mine.empty()) return fail(Status::Rejected);
    if (status) *status = Status::Taken;
    return mine;
}

std::vector<std::pair<std::uint8_t, Bytes>> HostE2E::take_other_sess() {
    std::vector<std::pair<std::uint8_t, Bytes>> v;
    v.swap(other_sess_);
    return v;
}

std::uint32_t HostE2E::note_guest_epoch(std::uint32_t seen) {
    // Unauthenticated: a guest may name anything. Take it only within 2^16 of the FIXED base (note_limit_), so repeated calls
    // cannot climb past it however they are spaced.
    if (seen > highest_ && seen <= note_limit_) highest_ = seen;
    return highest_;
}

std::optional<Bytes> HostE2E::seal_app(const Bytes& plaintext, std::uint8_t my_slot) {
    if (my_slot != 0) return std::nullopt;  // only the host uses slot 0; a guest's slot would share that guest's nonce space
    return core_.seal(my_slot, plaintext);
}
std::optional<Bytes> HostE2E::open_app(const Bytes& body, std::uint8_t from_slot) {
    if (from_slot == 0) return std::nullopt;  // the host's own slot: a reflected copy of its own packet
    return core_.open(from_slot, body);
}

Blob HostE2E::save() {
    Blob b;
    b.mark = core_.has_session() ? core_.prepare_save() : 0;
    const std::array<std::uint8_t, 32> key = core_.has_session() ? core_.key() : std::array<std::uint8_t, 32>{};
    put_header(b.bytes, kRoleHost, core_, b.mark, key);
    b.bytes.push_back(std::uint8_t(guests_.size()));
    for (const auto& [s, g] : guests_) {
        b.bytes.push_back(s);
        put_arr(b.bytes, g.key_hash);
        put_arr(b.bytes, g.xpub);
    }
    seal_crc(b.bytes);
    return b;
}

std::optional<HostE2E> HostE2E::restore(const Blob& blob, Ed25519Keys identity, Rng& rng) {
    Head h;
    const Bytes& b = blob.bytes;
    if (b.size() < kHostBlobFixed || !read_head(b, kRoleHost, h)) return std::nullopt;
    const std::size_t n = b[51];
    if (n > kMaxGuests || b.size() != kHostBlobFixed + n * kGuestRecLen) return std::nullopt;
    HostE2E host(identity, &rng);
    for (std::size_t i = 0; i < n; i++) {
        const std::uint8_t* p = &b[52 + i * kGuestRecLen];
        GuestInfo g{p[0], get_arr<32>(p + 1), get_arr<32>(p + 33)};
        if (g.slot == 0 || host.guests_.count(g.slot)) return std::nullopt;
        host.guests_[g.slot] = g;
    }
    if (h.has_session) host.core_.restore_session(h.key, h.epoch, h.mark);
    host.highest_ = h.epoch;
    host.note_limit_ = std::uint64_t(h.epoch) + kMaxEpochJump;
    return host;
}

}  // namespace skyonline
