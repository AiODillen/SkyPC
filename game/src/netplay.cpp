#include "netplay.hpp"

#include <algorithm>
#include <cstring>

namespace netplay {
namespace {

// Datagram: "SKN1", u32 ack (the next fragment expected), u32 ack bits (ack+1+n arrived early), then at most one
// fragment: u32 seq, u8 flags (1: last fragment of its message), data.
constexpr std::uint8_t kMagic[4] = {'S', 'K', 'N', '1'};
constexpr std::size_t kHeader = 12, kFragmentHeader = 5, kFragmentData = kMaxDatagram - kHeader - kFragmentHeader;
constexpr std::uint32_t kWindow = 128;                // fragments in flight
constexpr std::uint64_t kResendMs = 100, kKeepMs = 1000;
constexpr std::size_t kMaxMessage = 2 * kMaxSave + 4096;
constexpr std::uint64_t kMaxLead = 60;                // frames the host may run ahead of a guest
constexpr std::size_t kMaxWaitingPads = 4;            // beyond this a guest's pads are merged, so its delay does not grow
constexpr std::size_t kMaxQueuedFrames = 4096;

enum : std::uint8_t { kHello = 1, kWelcome, kRefuse, kReady, kInput, kFrame, kPlayed, kHash, kDesync, kBye, kMail, kRoster };

struct Writer {
    Bytes b;
    explicit Writer(std::uint8_t type) { u8(type); }
    Writer() = default;
    void u8(std::uint8_t v) { b.push_back(v); }
    void u16(std::uint16_t v) { u8(std::uint8_t(v >> 8)), u8(std::uint8_t(v)); }
    void u32(std::uint32_t v) { u16(std::uint16_t(v >> 16)), u16(std::uint16_t(v)); }
    void u64(std::uint64_t v) { u32(std::uint32_t(v >> 32)), u32(std::uint32_t(v)); }
    void f32(float v) {
        std::uint32_t bits;
        std::memcpy(&bits, &v, 4);
        u32(bits);
    }
    void blob(const std::uint8_t* p, std::size_t n) { u32(std::uint32_t(n)), b.insert(b.end(), p, p + n); }
    void blob(const Bytes& v) { blob(v.data(), v.size()); }
    void str(const std::string& s) { blob(reinterpret_cast<const std::uint8_t*>(s.data()), s.size()); }
    void pad(const Pad& p) {
        u32(p.held), u32(p.pressed), u8(p.touching), u16(std::uint16_t(p.x)), u16(std::uint16_t(p.y));
        f32(p.ax), f32(p.ay), u8(p.analog);
    }
};

// Everything from a peer is read through this: a short or oversized field makes ok false and reads zeroes.
struct Reader {
    const std::uint8_t* p;
    std::size_t n;
    bool ok = true;
    const std::uint8_t* get(std::size_t k) {
        static const std::uint8_t zero[8] = {};
        if (k > n || !ok) {
            ok = false;
            return zero;
        }
        const std::uint8_t* at = p;
        p += k, n -= k;
        return at;
    }
    std::uint8_t u8() { return *get(1); }
    std::uint16_t u16() {
        const auto hi = u8();
        return std::uint16_t(hi << 8 | u8());
    }
    std::uint32_t u32() {
        const auto hi = u16();
        return std::uint32_t(hi) << 16 | u16();
    }
    std::uint64_t u64() {
        const auto hi = u32();
        return std::uint64_t(hi) << 32 | u32();
    }
    float f32() {
        const std::uint32_t bits = u32();
        float v;
        std::memcpy(&v, &bits, 4);
        return v;
    }
    Bytes blob(std::size_t limit) {
        const std::size_t k = u32();
        if (!ok || k > limit || k > n) {
            ok = false;
            return {};
        }
        Bytes out(p, p + k);
        p += k, n -= k;
        return out;
    }
    std::string str(std::size_t limit) {
        const Bytes b = blob(limit);
        return std::string(b.begin(), b.end());
    }
    Pad pad() {
        Pad v;
        v.held = u32(), v.pressed = u32(), v.touching = u8() != 0;
        v.x = std::int16_t(u16()), v.y = std::int16_t(u16());
        const auto axis = [](float a) { return a >= -1 && a <= 1 ? a : a > 1 ? 1.f : a < -1 ? -1.f : 0.f; };  // (not a number: 0)
        v.ax = axis(f32()), v.ay = axis(f32()), v.analog = u8();
        if (v.analog > 2) v.analog = 0;
        return v;
    }
};

}  // namespace

void Link::send(const Bytes& message) {
    std::size_t at = 0;
    do {
        const std::size_t k = std::min(kFragmentData, message.size() - at);
        Fragment f;
        f.seq = next_seq_++;
        f.data.assign(message.begin() + at, message.begin() + at + k);
        at += k;
        f.last = at == message.size();
        out_.push_back(std::move(f));
    } while (at < message.size());
}

bool Link::receive(const std::uint8_t* data, std::size_t size, std::uint64_t now) {
    if (size < kHeader || size > kMaxReceive || std::memcmp(data, kMagic, 4) != 0) return false;
    Reader r{data + 4, size - 4};
    const std::uint32_t ack = r.u32(), bits = r.u32();
    if (ack > next_seq_) return false;  // acknowledges what was never sent
    last_heard_ = now;
    while (!out_.empty() && out_.front().seq < ack) out_.pop_front();
    if (bits)
        out_.erase(std::remove_if(out_.begin(), out_.end(),
                                  [&](const Fragment& f) { return f.seq > ack && f.seq - ack <= 32 && (bits >> (f.seq - ack - 1) & 1); }),
                   out_.end());
    if (r.n < kFragmentHeader) return true;
    const std::uint32_t seq = r.u32();
    const bool last = r.u8() & 1;
    ack_due_ = true;  // (also for one already seen: the acknowledgement was lost)
    if (seq < expected_ || seq - expected_ >= 2 * kWindow) return true;
    early_.emplace(seq, std::make_pair(last, Bytes(r.p, r.p + r.n)));
    for (auto it = early_.find(expected_); it != early_.end(); it = early_.find(expected_)) {
        partial_.insert(partial_.end(), it->second.second.begin(), it->second.second.end());
        if (partial_.size() > kMaxMessage) broken_ = true, partial_.clear();
        if (it->second.first) ready_.push_back(std::move(partial_)), partial_.clear();
        early_.erase(it);
        expected_++;
    }
    return true;
}

bool Link::take(Bytes& message) {
    if (ready_.empty()) return false;
    message = std::move(ready_.front());
    ready_.pop_front();
    return true;
}

std::vector<Bytes> Link::flush(std::uint64_t now) {
    std::uint32_t bits = 0;
    for (const auto& [seq, unused] : early_)
        if (seq > expected_ && seq - expected_ <= 32) bits |= 1u << (seq - expected_ - 1);
    const auto header = [&] {
        Writer w;
        for (const std::uint8_t c : kMagic) w.u8(c);
        w.u32(expected_), w.u32(bits);
        return w;
    };
    std::vector<Bytes> out;
    for (Fragment& f : out_) {
        if (f.seq - out_.front().seq >= kWindow) break;
        if (f.sends && now - f.sent_at < (kResendMs << std::min(f.sends - 1, 3))) continue;
        Writer w = header();
        w.u32(f.seq), w.u8(f.last);
        w.b.insert(w.b.end(), f.data.begin(), f.data.end());
        out.push_back(std::move(w.b));
        f.sent_at = now, f.sends++;
    }
    if (out.empty() && (ack_due_ || now - last_sent_ >= kKeepMs)) out.push_back(header().b);
    if (!out.empty()) last_sent_ = now, ack_due_ = false;
    return out;
}

bool Link::dead(std::uint64_t now) const {
    return broken_ || (last_heard_ && now > last_heard_ + kLinkTimeoutMs);
}

Host::Host(std::string game, Start start) : game_(std::move(game)), start_(std::move(start)) {}

void Host::receive(std::uint64_t peer, const std::uint8_t* data, std::size_t size, std::uint64_t now) {
    int slot = 0;
    for (int i = 1; i < kMaxPlayers; i++)
        if (guest_[i].peer == peer && !guest_[i].gone) slot = i;
    if (!slot) {
        // A new peer takes a free seat, only before the game began. Only a first fragment starts one, so a straggler
        // from a guest that left does not take a seat.
        if (begun_ || size < kHeader + kFragmentHeader) return;
        Reader r{data + kHeader, size - kHeader};
        if (r.u32() != 0) return;
        if (named_ && peer > 0 && peer < std::uint64_t(kMaxPlayers) && (!guest_[peer].peer || guest_[peer].gone)) slot = int(peer);
        for (int i = 1; i < kMaxPlayers && !slot; i++)
            if (!guest_[i].peer || guest_[i].gone) slot = i;
        if (!slot) return;
        guest_[slot] = Guest{};
        guest_[slot].peer = peer;
        if (!guest_[slot].link.receive(data, size, now)) {
            guest_[slot] = Guest{};
            return;
        }
    } else {
        guest_[slot].link.receive(data, size, now);
    }
    Bytes message;
    while (!guest_[slot].gone && guest_[slot].link.take(message)) handle(slot, message);
}

void Host::forget(std::uint64_t peer) {
    for (int i = 1; i < kMaxPlayers; i++)
        if (peer && guest_[i].peer == peer) guest_[i] = Guest{};
}

void Host::drop(Guest& g) {
    g.gone = true;
    g.joined = g.ready = false;
    g.pads.clear();
}

void Host::handle(int slot, const Bytes& message) {
    Guest& g = guest_[slot];
    Reader r{message.data(), message.size()};
    const std::uint8_t type = r.u8();
    if (!g.joined) {
        const std::uint16_t protocol = r.u16();
        const std::string game = r.str(256);
        std::string why;
        if (type != kHello || !r.ok)
            why = "not a SkyPC player";
        else if (protocol != kProtocol || game != game_)
            why = "the host runs another version of SkyPC or another ROM";
        if (!why.empty()) {
            Writer w(kRefuse);
            w.str(why);
            g.link.send(w.b);  // (kept until flushed; the seat is taken by the next newcomer)
            drop(g);
            return;
        }
        g.joined = true;
        Writer w(kWelcome);
        w.u8(std::uint8_t(slot)), w.str(start_.require), w.blob(start_.save), w.blob(start_.console);
        g.link.send(w.b);
        return;
    }
    switch (type) {
    case kReady: g.ready = true, g.character = r.blob(256); break;
    case kInput: {
        const Pad p = r.pad();
        if (r.ok && g.pads.size() < 256) g.pads.push_back(p);
        break;
    }
    case kPlayed: {
        const std::uint64_t n = r.u64();
        if (r.ok && n <= made_) g.played = std::max(g.played, n);
        break;
    }
    case kHash: {
        const std::uint64_t n = r.u64(), v = r.u64();
        if (r.ok && n <= made_ && g.hashes.size() < 256) g.hashes[n] = v, compare(g, slot);
        break;
    }
    case kBye: drop(g); break;
    case kMail: {
        const int to = r.u8();
        r.u8();  // (who it says it is from: the seat decides)
        const Bytes data = r.blob(kMaxMessage - 16);
        if (r.ok) deliver(slot, to, data);
        break;
    }
    default: break;
    }
}

std::vector<std::pair<std::uint64_t, Bytes>> Host::flush(std::uint64_t now) {
    std::vector<std::pair<std::uint64_t, Bytes>> out;
    for (Guest& g : guest_)
        if (g.peer && !g.gone && g.link.dead(now)) drop(g);
    if (const unsigned mask = present(); mask != roster_) {
        roster_ = mask;
        Writer w(kRoster);
        w.u8(std::uint8_t(mask));
        for (Guest& g : guest_)
            if (g.joined) g.link.send(w.b);
    }
    for (int i = 1; i < kMaxPlayers; i++) {
        Guest& g = guest_[i];
        if (!g.peer) continue;
        // (a refused guest still gets the refusal, until it is acknowledged)
        if (g.gone && g.link.idle()) continue;
        if (g.gone && g.link.dead(now)) continue;
        for (Bytes& d : g.link.flush(now)) out.emplace_back(g.peer, std::move(d));
    }
    return out;
}

unsigned Host::present() const {
    unsigned mask = 1;
    for (int i = 1; i < kMaxPlayers; i++)
        if (guest_[i].joined) mask |= 1u << i;
    return mask;
}

namespace {
Bytes mail_message(int to, int from, const Bytes& data) {
    Writer w(kMail);
    w.u8(std::uint8_t(to)), w.u8(std::uint8_t(from)), w.blob(data);
    return w.b;
}
}  // namespace

void Host::deliver(int from, int to, const Bytes& data) {
    if (from != 0 && (to == 0 || to == kEveryone) && mail_.size() < kMaxQueuedMail && mail_bytes_ + data.size() <= kMaxQueuedMailBytes)
        mail_.push_back({from, data}), mail_bytes_ += data.size();
    for (int i = 1; i < kMaxPlayers; i++)
        if (i != from && (to == i || to == kEveryone) && guest_[i].joined) guest_[i].link.send(mail_message(to, from, data));
}

void Host::mail(int to, const Bytes& data) { deliver(0, to, data); }

bool Host::take_mail(Mail& out) {
    if (mail_.empty()) return false;
    out = std::move(mail_.front());
    mail_.pop_front();
    mail_bytes_ -= out.data.size();
    return true;
}

void Host::end() {
    for (Guest& g : guest_)
        if (g.joined) g.link.send(Writer(kBye).b);
}

bool Host::idle() const {
    for (const Guest& g : guest_)
        if (g.joined && !g.link.idle()) return false;
    return true;
}

int Host::guests() const {
    int n = 0;
    for (const Guest& g : guest_) n += g.joined;
    return n;
}

bool Host::all_ready() const {
    for (const Guest& g : guest_)
        if (g.joined && !g.ready) return false;
    return true;
}

bool Host::can_advance() const {
    for (const Guest& g : guest_)
        if (g.joined && made_ > g.played + kMaxLead) return false;
    return true;
}

bool Host::pad(int slot, Pad& out) {
    if (slot < 1 || slot >= kMaxPlayers || !guest_[slot].joined) return false;
    Guest& g = guest_[slot];
    Pad p = g.last;
    p.pressed = 0;  // nothing new arrived: the buttons stay held
    if (!g.pads.empty()) {
        p = g.pads.front();
        g.pads.pop_front();
        while (g.pads.size() > kMaxWaitingPads) {  // too far behind: skip ahead without losing a press
            const std::uint32_t pressed = p.pressed;
            p = g.pads.front();
            g.pads.pop_front();
            p.pressed |= pressed;
        }
    }
    g.last = out = p;
    return true;
}

void Host::send(const Frame& frame) {
    made_ = frame.number;
    Writer w(kFrame);
    w.u64(frame.number), w.pad(frame.input), w.u8(std::uint8_t(std::min<std::size_t>(frame.steps.size(), 255)));
    for (std::size_t i = 0; i < frame.steps.size() && i < 255; i++) w.str(frame.steps[i]);
    for (Guest& g : guest_)
        if (g.joined) g.link.send(w.b);
}

void Host::hash(std::uint64_t number, std::uint64_t value) {
    hashes_[number] = value;
    while (hashes_.size() > 64) hashes_.erase(hashes_.begin());
    for (int i = 1; i < kMaxPlayers; i++)
        if (guest_[i].joined) compare(guest_[i], i);
}

void Host::compare(Guest& g, int slot) {
    for (auto it = g.hashes.begin(); it != g.hashes.end();) {
        const auto mine = hashes_.find(it->first);
        if (mine == hashes_.end()) {
            ++it;
            continue;
        }
        if (mine->second != it->second && !desync_) {
            desync_ = it->first;
            desync_slot_ = slot;
            Writer w(kDesync);
            w.u64(desync_);
            for (Guest& other : guest_)
                if (other.joined) other.link.send(w.b);
        }
        it = g.hashes.erase(it);
    }
}

Client::Client(std::string game) {
    Writer w(kHello);
    w.u16(kProtocol), w.str(game);
    link_.send(w.b);
}

void Client::receive(const std::uint8_t* data, std::size_t size, std::uint64_t now) {
    link_.receive(data, size, now);
    Bytes message;
    while (link_.take(message)) handle(message);
}

std::vector<Bytes> Client::flush(std::uint64_t now) {
    if (error_.empty() && link_.dead(now)) fail(End::HostSilent, "the host does not answer");
    return link_.flush(now);
}

void Client::handle(const Bytes& message) {
    Reader r{message.data(), message.size()};
    switch (r.u8()) {
    case kWelcome: {
        const int slot = r.u8();
        Start s;
        s.require = r.str(4096), s.save = r.blob(kMaxSave), s.console = r.blob(kMaxSave);
        if (r.ok && slot >= 1 && slot < kMaxPlayers)
            slot_ = slot, start_data_ = std::move(s), have_start_ = true;
        else
            fail(End::Broken, "the host sent a broken welcome");
        break;
    }
    case kRefuse: {
        const std::string why = r.str(256);
        fail(End::Refused, why.empty() ? "the host refused" : why);
        break;
    }
    case kFrame: {
        Frame f;
        f.number = r.u64(), f.input = r.pad();
        for (int i = r.u8(); i > 0 && r.ok; i--) f.steps.push_back(r.str(256));
        if (!r.ok || frames_.size() >= kMaxQueuedFrames)
            fail(End::Broken, "the host sent a broken frame");
        else
            frames_.push_back(std::move(f));
        break;
    }
    case kDesync: {
        const std::uint64_t n = r.u64();
        if (r.ok) desync_ = n;
        break;
    }
    case kBye: fail(End::HostEnded, "the host ended the session"); break;
    case kMail: {
        r.u8();
        const int from = r.u8();
        Bytes data = r.blob(kMaxMessage - 16);
        if (r.ok && from < kMaxPlayers && mail_.size() < kMaxQueuedMail && mail_bytes_ + data.size() <= kMaxQueuedMailBytes)
            mail_bytes_ += data.size(), mail_.push_back({from, std::move(data)});
        break;
    }
    case kRoster: {
        const unsigned mask = r.u8();
        if (r.ok) present_ = mask & ((1u << kMaxPlayers) - 1);
        break;
    }
    default: break;
    }
}

void Client::ready(const Bytes& character) {
    Writer w(kReady);
    w.blob(character);
    link_.send(w.b);
}

void Client::input(const Pad& pad) {
    Writer w(kInput);
    w.pad(pad);
    link_.send(w.b);
}

bool Client::take(Frame& frame) {
    if (frames_.empty()) return false;
    frame = std::move(frames_.front());
    frames_.pop_front();
    return true;
}

void Client::played(std::uint64_t number) {
    if (number < reported_ + 8) return;
    reported_ = number;
    Writer w(kPlayed);
    w.u64(number);
    link_.send(w.b);
}

void Client::hash(std::uint64_t number, std::uint64_t value) {
    Writer w(kHash);
    w.u64(number), w.u64(value);
    link_.send(w.b);
}

void Client::mail(int to, const Bytes& data) { link_.send(mail_message(to, slot_, data)); }

bool Client::take_mail(Mail& out) {
    if (mail_.empty()) return false;
    out = std::move(mail_.front());
    mail_.pop_front();
    mail_bytes_ -= out.data.size();
    return true;
}

void Client::leave() { link_.send(Writer(kBye).b); }

}  // namespace netplay
