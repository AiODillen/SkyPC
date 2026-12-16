// The carrier of online play; see relay_link.hpp. Never log anything from here: tickets, keys, credentials, session keys, payloads.
#include "skyonline/relay_link.hpp"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#endif

#include <algorithm>
#include <chrono>
#include <cstring>
#include <variant>

#include <sodium.h>

namespace skyonline {

namespace {

// The Session's datagram must fit an E2E APP body, which must fit a relay DATA body (1157 bytes): 1100 + 29 <= 1157.
static_assert(netplay::kMaxDatagram + kAppOverhead <= kMaxBody, "netplay::kMaxDatagram too big for the relay carrier");
static_assert(RelayLink::kMaxPayload == kMaxBody - kAppOverhead, "kMaxPayload is the APP limit");

constexpr std::uint8_t kTypeKeyx = 0x01, kTypeSess = 0x02, kTypeApp = 0x03;

// ---- sockets ---------------------------------------------------------------------------------------------------------------

#ifdef _WIN32
using SocketHandle = SOCKET;
constexpr SocketHandle kNoSocket = INVALID_SOCKET;
void close_socket(SocketHandle s) { closesocket(s); }
bool winsock_ready() {
    static const bool ok = [] {
        WSADATA wsa;
        return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }();
    return ok;
}
bool would_block() { return WSAGetLastError() == WSAEWOULDBLOCK; }
// An ICMP "port unreachable" for an earlier send shows up as a receive error on Windows: not a reason to stop.
bool transient_error() {
    const int e = WSAGetLastError();
    return e == WSAECONNRESET || e == WSAEINTR || e == WSAENETRESET;
}
#else
using SocketHandle = int;
constexpr SocketHandle kNoSocket = -1;
void close_socket(SocketHandle s) { close(s); }
bool winsock_ready() { return true; }
bool would_block() { return errno == EAGAIN || errno == EWOULDBLOCK; }
bool transient_error() { return errno == EINTR || errno == ECONNREFUSED || errno == ECONNRESET; }
#endif

class SystemUdp : public UdpSocket {
public:
    static std::unique_ptr<UdpSocket> open() {
        if (!winsock_ready()) return nullptr;
        const SocketHandle s = socket(AF_INET, SOCK_DGRAM, 0);
        if (s == kNoSocket) return nullptr;
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        a.sin_port = 0;
        bool ok = bind(s, reinterpret_cast<const sockaddr*>(&a), sizeof a) == 0;
#ifdef _WIN32
        u_long nonblocking = 1;
        ok = ok && ioctlsocket(s, FIONBIO, &nonblocking) == 0;
#else
        const int flags = fcntl(s, F_GETFL, 0);
        ok = ok && flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
        if (!ok) {
            close_socket(s);
            return nullptr;
        }
        const int buffer = 1 << 20;  // (a burst of a few hundred datagrams between two frames)
        setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&buffer), sizeof buffer);
        return std::unique_ptr<UdpSocket>(new SystemUdp(s));
    }
    ~SystemUdp() override { close_socket(s_); }
    bool send_to(const Endpoint& to, const std::uint8_t* d, std::size_t n) override {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(to.ip);
        a.sin_port = htons(to.port);
        const auto r = sendto(s_, reinterpret_cast<const char*>(d), int(n), 0, reinterpret_cast<const sockaddr*>(&a), sizeof a);
        return r == static_cast<decltype(r)>(n);
    }
    int recv_from(std::uint8_t* buf, std::size_t cap, Endpoint& from) override {
        for (int tries = 0; tries < 4; tries++) {
            sockaddr_in a{};
            socklen_t size = sizeof a;
            const auto r = recvfrom(s_, reinterpret_cast<char*>(buf), int(cap), 0, reinterpret_cast<sockaddr*>(&a), &size);
            if (r >= 0) {
                from.ip = ntohl(a.sin_addr.s_addr);
                from.port = ntohs(a.sin_port);
                return int(r);  // (a zero-length datagram is 0: the caller skips it and reads on)
            }
            if (would_block()) return kRecvNothing;
            if (!transient_error()) return kRecvError;
        }
        return kRecvNothing;
    }
    Endpoint local() const override {
        sockaddr_in a{};
        socklen_t size = sizeof a;
        if (getsockname(s_, reinterpret_cast<sockaddr*>(&a), &size) != 0) return {};
        return {ntohl(a.sin_addr.s_addr), ntohs(a.sin_port)};
    }

private:
    explicit SystemUdp(SocketHandle s) : s_(s) {}
    SocketHandle s_;
};

bool parse_port(const std::string& s, std::uint16_t& port) {
    if (s.empty() || s.size() > 5) return false;
    std::uint32_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + std::uint32_t(c - '0');
    }
    if (v == 0 || v > 65535) return false;
    port = std::uint16_t(v);
    return true;
}

bool valid_room(const std::string& r) {
    if (r.empty() || r.size() > 64) return false;
    for (char c : r)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    return true;
}

std::uint32_t get32(const std::uint8_t* p) { return std::uint32_t(p[0]) << 24 | std::uint32_t(p[1]) << 16 | std::uint32_t(p[2]) << 8 | p[3]; }

std::uint32_t crc32(const std::uint8_t* p, std::size_t n) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

// online_relay_<room>.bin: "SKRL" version(1) role(1: 1 guest, 2 host) slot(1) kicked count(1) credential(48) roster(100)
// kicked (8 x 32, newest last in the first `count` entries) CRC32.
constexpr std::uint8_t kRelayMagic[4] = {'S', 'K', 'R', 'L'};
constexpr std::size_t kRelayFileLen = 4 + 1 + 1 + 1 + 1 + kCredentialLen + kRosterLen + kKickedMax * 32 + 4;

}  // namespace

bool parse_endpoint_literal(const std::string& host_port, Endpoint& out) {
    const auto colon = host_port.rfind(':');
    if (colon == std::string::npos || colon == 0) return false;
    std::uint16_t port = 0;
    if (!parse_port(host_port.substr(colon + 1), port)) return false;
    std::uint32_t ip = 0;
    int parts = 0;
    std::size_t i = 0;
    const std::string host = host_port.substr(0, colon);
    while (i <= host.size() && parts < 4) {
        std::size_t j = i;
        std::uint32_t v = 0;
        while (j < host.size() && host[j] >= '0' && host[j] <= '9') {
            v = v * 10 + std::uint32_t(host[j] - '0');
            if (++j - i > 3) return false;
        }
        if (j == i || v > 255) return false;
        ip = ip << 8 | v;
        parts++;
        if (j == host.size()) {
            if (parts != 4) return false;
            out = {ip, port};
            return true;
        }
        if (host[j] != '.') return false;
        i = j + 1;
    }
    return false;
}

Resolver system_resolver() {
    return [](const std::string& host_port, Endpoint& out) {
        if (parse_endpoint_literal(host_port, out)) return true;
        const auto colon = host_port.rfind(':');
        if (colon == std::string::npos || colon == 0) return false;
        std::uint16_t port = 0;
        const std::string name = host_port.substr(0, colon);
        if (!parse_port(host_port.substr(colon + 1), port) || name.size() > 253) return false;
        if (!winsock_ready()) return false;
        addrinfo hints{}, *found = nullptr;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        if (getaddrinfo(name.c_str(), std::to_string(port).c_str(), &hints, &found) != 0 || !found) return false;  // (may block)
        const auto* a = reinterpret_cast<const sockaddr_in*>(found->ai_addr);
        out = {ntohl(a->sin_addr.s_addr), ntohs(a->sin_port)};
        freeaddrinfo(found);
        return true;
    };
}

SocketFactory system_socket_factory() {
    return []() { return SystemUdp::open(); };
}

// ---------------------------------------------------------------------------------------------------------------------------

struct RelayLink::LinkClock : Clock {
    const std::uint64_t* now = nullptr;
    std::uint64_t now_ms() const override { return now ? *now : 0; }
    void sleep_ms(std::uint64_t) override {}  // (the link never sleeps)
};

class RelayLink::Visitor {
public:
    explicit Visitor(RelayLink& l) : l_(l) {}
    void operator()(const relay_event::Welcome& e) { l_.on_welcome(e.slot, e.resumed); }
    void operator()(const relay_event::Peer& e) { l_.on_peer(e.slot, e.event, e.key_hash); }
    void operator()(const relay_event::Deliver& e) { l_.on_deliver(e.from_slot, e.body); }
    void operator()(const relay_event::Gone& e) { l_.on_gone(e.reason); }
    void operator()(const relay_event::Drain& e) {
        LinkEvent ev;
        ev.kind = LinkEvent::Kind::Drain;
        ev.value = e.seconds;
        l_.emit(ev);
    }
    void operator()(const relay_event::NeedNewTicket&) {
        // The files stay: a host asks for a new ticket for its live room and starts again with the same E2E state.
        l_.close(0, LinkEvent::Kind::NeedNewTicket, false);
    }
    void operator()(const relay_event::Unreachable&) {
        LinkEvent ev;
        ev.kind = LinkEvent::Kind::Unreachable;
        l_.emit(ev);
        l_.fail("the relay does not answer");
    }
    void operator()(const relay_event::CredentialUpdated&) { l_.persist_relay(); }
    void operator()(const relay_event::Reconnecting&) {
        if (l_.state_ == LinkState::Closed || l_.state_ == LinkState::Failed) return;
        l_.state_ = LinkState::Reconnecting;
        LinkEvent ev;
        ev.kind = LinkEvent::Kind::Reconnecting;
        l_.emit(ev);
    }
    void operator()(const relay_event::ResumeFailed&) { l_.close(0, LinkEvent::Kind::ResumeFailed, true); }
    void operator()(const relay_event::Rebound&) {}
    void operator()(const relay_event::RebindFailed&) {}

private:
    RelayLink& l_;
};

RelayLink::RelayLink(LinkDeps deps, bool host) : d_(std::move(deps)), host_(host) {}

RelayLink::~RelayLink() {
    sodium_memzero(d_.identity.secret.data(), d_.identity.secret.size());
    // (the files are left alone: a destroyed link looks like a crash, and a restart resumes from them)
}

std::unique_ptr<RelayLink> RelayLink::make(LinkDeps deps, bool host) {
    std::unique_ptr<RelayLink> l(new RelayLink(std::move(deps), host));
    l->init_net();
    return l;
}

void RelayLink::fail(const std::string& why) {
    state_ = LinkState::Failed;
    if (error_.empty()) error_ = why;
    inbox_.clear();
    sock_.reset();
}

namespace {
// The events that end or break the visit: the game must see them however many others were dropped.
bool terminal_event(LinkEvent::Kind k) {
    using K = LinkEvent::Kind;
    return k == K::Closed || k == K::NeedRejoin || k == K::ResumeFailed || k == K::Unreachable || k == K::CannotRekey;
}
}  // namespace

void RelayLink::emit(LinkEvent e) {
    if (events_.size() >= kMaxEvents) {
        if (!terminal_event(e.kind)) return;
        // Full: a terminal event takes a place that is worth less than it. In this order: the oldest event of its own kind (CannotRekey
        // is emitted again and again while epochs are used up: a repeat must not crowd out anything else), the oldest CannotRekey
        // (a repeat of a message the game already has), and last the oldest ordinary event. Closed, which ends the visit, always gets in.
        auto it = std::find_if(events_.begin(), events_.end(), [&](const LinkEvent& x) { return x.kind == e.kind; });
        if (it == events_.end())
            it = std::find_if(events_.begin(), events_.end(),
                              [](const LinkEvent& x) { return x.kind == LinkEvent::Kind::CannotRekey; });
        if (it == events_.end())
            it = std::find_if(events_.begin(), events_.end(), [](const LinkEvent& x) { return !terminal_event(x.kind); });
        if (it == events_.end()) return;
        events_.erase(it);
    }
    events_.push_back(std::move(e));
}

void RelayLink::flush_out() {
    if (!relay_ || !sock_) return;
    for (const Bytes& d : relay_->poll(now_)) sock_->send_to(relay_ep_, d.data(), d.size());
}

// A LEAVE is one UDP datagram and nothing polls the link once it is closed: what is queued goes out a few times (the relay
// drops the copies it already has by their counter), so that one lost datagram does not leave the member behind.
void RelayLink::send_leave() {
    if (!relay_ || !sock_) return;
    for (const Bytes& d : relay_->poll(now_))
        for (int copy = 0; copy < kLeaveCopies; ++copy) sock_->send_to(relay_ep_, d.data(), d.size());
}

void RelayLink::leave_now() {
    if (relay_) relay_->leave();
    send_leave();  // (leave() only queues the LEAVE)
}

bool RelayLink::set_host_hash(const std::string& host_tag, const std::optional<Key32>& expected) {
    const auto pin_hash = d_.pins->pinned_hash(host_tag);
    std::optional<Key32> want = expected;
    if (pin_hash) {
        if (want && *want != *pin_hash) {
            fail("the host's key hash differs from the key pinned for its tag");
            return false;
        }
        want = pin_hash;
    }
    if (!want) {
        fail("the host's key is not known: no pin for its tag and no key hash from the service");
        return false;
    }
    host_hash_ = *want;
    return true;
}

std::vector<LinkEvent> RelayLink::take_events() {
    std::vector<LinkEvent> v(events_.begin(), events_.end());
    events_.clear();
    return v;
}

void RelayLink::init_net() {
    own_hash_ = key_hash_of(d_.identity.pub);
    rng_ = d_.rng ? d_.rng : &system_rng();
    if (!d_.pins) return fail("no pin store");
    if (!d_.server_ms) return fail("no clock");
    if (!valid_room(d_.room)) return fail("bad room id");
    if (!crypto_init()) return fail("the crypto library did not start");
    e2e_path_ = d_.dir / ("online_e2e_" + d_.room + ".bin");
    relay_path_ = d_.dir / ("online_relay_" + d_.room + ".bin");
    now_ = std::uint64_t(std::max<std::int64_t>(0, d_.server_ms()));
    clock_ = std::make_unique<LinkClock>();
    clock_->now = &now_;
    // The relay's address is resolved once, here (a failure is a clean Failed state; see the header about blocking).
    if (d_.relay_endpoint) {
        relay_ep_ = *d_.relay_endpoint;
    } else {
        const Resolver resolve = d_.resolve ? d_.resolve : system_resolver();
        if (!resolve(d_.relay, relay_ep_) || relay_ep_.port == 0) return fail("cannot resolve the relay address");
    }
    sock_ = d_.open_socket ? d_.open_socket() : system_socket_factory()();
    if (!sock_) return fail("cannot open a UDP socket");
    relay_ = std::make_unique<RelayClient>(d_.identity, rng_);
    if (d_.pins->was_reset() && !pins_reset_reported_) {
        pins_reset_reported_ = true;
        LinkEvent ev;
        ev.kind = LinkEvent::Kind::PinsReset;
        emit(ev);
    }
}

std::unique_ptr<RelayLink> RelayLink::host(LinkDeps deps, const Id16& ticket) {
    auto l = make(std::move(deps), true);
    if (l->state_ == LinkState::Failed) return l;
    bool damaged = false;
    if (l->load_host_blob(damaged)) {
        l->e2e_restored_ = true;
    } else {
        l->hoste_.emplace(l->d_.identity, 0, *l->rng_);
        l->recover_ = damaged;  // a damaged blob: guests may hold epochs we lost
    }
    l->relay_->connect(ticket, l->now_);
    return l;
}

std::unique_ptr<RelayLink> RelayLink::join(LinkDeps deps, const Id16& ticket, const std::string& host_tag,
                                           const std::optional<Key32>& expected_host_hash) {
    auto l = make(std::move(deps), false);
    if (l->state_ == LinkState::Failed) return l;
    if (!valid_tag(host_tag)) {
        l->fail("the host's tag is not usable");
        return l;
    }
    if (!l->set_host_hash(host_tag, expected_host_hash)) return l;
    l->host_tag_ = host_tag;
    l->guest_.emplace(l->d_.identity, *l->rng_, *l->clock_);  // a fresh X25519 pair for this JOIN
    l->relay_->connect(ticket, l->now_);
    return l;
}

std::unique_ptr<RelayLink> RelayLink::resume_host(LinkDeps deps) {
    auto l = make(std::move(deps), true);
    if (l->state_ == LinkState::Failed) return l;
    Credential cred;
    std::vector<Key32> kicked;
    if (!l->load_relay_file(cred, kicked)) {
        l->fail("nothing to resume");
        return l;
    }
    bool damaged = false;
    if (l->load_host_blob(damaged)) {
        l->e2e_restored_ = true;
    } else {
        l->hoste_.emplace(l->d_.identity, 0, *l->rng_);
        l->recover_ = true;  // state lost: the guests may hold any epoch
    }
    l->resumed_start_ = true;
    l->relay_->resume(cred, kicked, l->now_);
    sodium_memzero(cred.bytes48.data(), cred.bytes48.size());
    return l;
}

std::unique_ptr<RelayLink> RelayLink::resume_join(LinkDeps deps, const std::string& host_tag,
                                                  const std::optional<Key32>& expected_host_hash) {
    auto l = make(std::move(deps), false);
    if (l->state_ == LinkState::Failed) return l;
    if (!valid_tag(host_tag)) {
        l->fail("the host's tag is not usable");
        return l;
    }
    if (!l->set_host_hash(host_tag, expected_host_hash)) return l;
    l->host_tag_ = host_tag;
    Credential cred;
    std::vector<Key32> kicked;
    if (!l->load_relay_file(cred, kicked)) {
        l->fail("nothing to resume");
        return l;
    }
    if (l->load_guest_blob()) {
        l->e2e_restored_ = true;  // the old session is NOT used until a newer SESS arrives (fresh_sess_ stays false)
    } else {
        l->guest_.emplace(l->d_.identity, *l->rng_, *l->clock_);  // a new visit: a new X25519 pair, a new KEYX
    }
    l->resumed_start_ = true;
    l->relay_->resume(cred, kicked, l->now_);
    sodium_memzero(cred.bytes48.data(), cred.bytes48.size());
    return l;
}

netplay::Session::Carrier RelayLink::carrier() {
    netplay::Session::Carrier c;
    c.send = [this](std::uint64_t peer, const Bytes& d) { send(peer, d); };
    c.receive = [this](std::uint64_t& peer, Bytes& d) { return receive(peer, d); };
    return c;
}

std::uint32_t RelayLink::epoch() const {
    if (host_) return hoste_ ? hoste_->epoch() : 0;
    return guest_ ? guest_->epoch() : 0;
}

std::vector<MemberInfo> RelayLink::members() const {
    std::vector<MemberInfo> v;
    for (const auto& [slot, m] : members_) {
        MemberInfo i;
        i.slot = slot;
        i.key_hash = m.hash;
        i.tag = m.tag;
        i.keyed = host_ ? m.keyed : (slot == 0 && fresh_sess_);
        i.blocked = m.blocked();
        v.push_back(std::move(i));
    }
    return v;
}

std::string RelayLink::tag_for(const Key32& hash) const {
    if (!d_.tag_of) return {};
    std::string t = d_.tag_of(hash);
    return valid_tag(t) ? t : std::string();  // never anything unsanitised
}

// ---- pump --------------------------------------------------------------------------------------------------------------------

void RelayLink::pump() {
    if (state_ == LinkState::Failed || state_ == LinkState::Closed || !d_.server_ms) return;
    pump(std::uint64_t(std::max<std::int64_t>(0, d_.server_ms())));
}

void RelayLink::pump(std::uint64_t now_ms) {
    if (state_ == LinkState::Failed || state_ == LinkState::Closed || !sock_ || !relay_) return;
    now_ = now_ms;
    std::uint8_t buf[2048];  // (a relay datagram is at most 1200 bytes)
    for (std::size_t i = 0; i < kMaxReadPerPump; i++) {
        Endpoint from;
        const int n = sock_->recv_from(buf, sizeof buf, from);
        if (n < 0) break;
        if (n == 0) continue;  // an empty datagram: nothing in it, the rest of the burst is still read
        if (from != relay_ep_) {  // only the relay's address and port are listened to
            stats_.foreign_dropped++;
            continue;
        }
        stats_.datagrams_in++;
        relay_->receive(buf, std::size_t(n), now_);
    }
    step();
}

// Sends what the relay client has, handles what it reported, runs the timers; repeats while that queued more (a few rounds at most).
void RelayLink::step() {
    for (int round = 0; round < 4; round++) {
        if (state_ == LinkState::Failed || state_ == LinkState::Closed) return;
        dirty_ = false;
        const std::vector<Bytes> out = relay_->poll(now_);
        for (const Bytes& d : out) {
            if (sock_) sock_->send_to(relay_ep_, d.data(), d.size());  // (a full socket buffer drops it: UDP)
        }
        const std::size_t handled = handle_events();
        timers();
        if (out.empty() && handled == 0 && !dirty_ && !(rekey_pending_ && relay_->connected() && !recovering_ && rekey_ready())) return;
    }
}

std::size_t RelayLink::handle_events() {
    std::size_t n = 0;
    Visitor v(*this);
    while (state_ != LinkState::Failed && state_ != LinkState::Closed) {
        auto e = relay_->next_event();
        if (!e) break;
        n++;
        std::visit(v, *e);
    }
    if (state_ != LinkState::Failed && state_ != LinkState::Closed) reconcile();
    return n;
}

bool RelayLink::rsend(std::uint8_t to, const Bytes& body) {
    const bool ok = relay_->send(to, body);
    if (ok) dirty_ = true;
    return ok;
}

void RelayLink::reconcile() {
    if (host_) {
        if (rekey_pending_ && relay_->connected() && !recovering_ && rekey_ready()) {
            rekey_pending_ = false;
            roster_wait_ = false;
            rekey_all();
        }
    } else if (keyx_now_ && relay_->connected()) {
        const auto it = members_.find(0);
        if (it != members_.end() && !it->second.conflict && pin_ok(0, it->second)) {
            keyx_now_ = false;
            send_keyx();
        }
    }
}

bool RelayLink::rekey_ready() const {
    if (!roster_wait_ || now_ >= roster_until_ || !hoste_) return true;
    for (const GuestInfo& g : hoste_->guests())
        if (!members_.count(g.slot)) return false;  // a remembered guest whose PEER has not arrived yet
    return true;
}

void RelayLink::timers() {
    if (state_ == LinkState::Failed || state_ == LinkState::Closed || !relay_->connected()) return;
    // Liveness: a member that sends but has heard nothing sealed for 15 s. (A relay that is quiet is asked for a KEEP_ACK after
    // 10 s by the relay client itself, so a healthy relay answers well before this.)
    if (have_sent_ && now_ >= last_send_ms_ && now_ - last_send_ms_ < kLivenessMs && relay_->heard_ago_ms() >= kLivenessMs) {
        if (relay_->reconnect(now_)) dirty_ = true;
        return;
    }
    if (host_) {
        if (recovering_ && now_ >= recovery_until_) {
            recovering_ = false;
            process_pending_keyx();
        }
        if (hoste_ && hoste_->has_session() && hoste_->rekey_needed()) rekey_pending_ = true;
        if (rekey_pending_ && !recovering_) reconcile();
        flush_sess();  // SESS held back by a failed write of the E2E file: retried each kPersistRetryMs
    } else if (guest_ && welcomed_ && !left_) {
        const bool waited = !fresh_sess_ && keyx_started_ && now_ >= keyx_first_ && now_ - keyx_first_ >= kSessWaitMs;
        if (guest_->needs_rejoin(now_) || waited) {
            LinkEvent ev;
            ev.kind = LinkEvent::Kind::NeedRejoin;
            emit(ev);
            leave_now();
            left_ = true;
            close(0, LinkEvent::Kind::NeedRejoin, true);
            return;
        }
        if (!fresh_sess_ && keyx_started_ && now_ >= keyx_next_) {
            const auto it = members_.find(0);
            if (it != members_.end() && !it->second.conflict && pin_ok(0, it->second)) send_keyx();
        }
    }
}

// ---- events from the relay ---------------------------------------------------------------------------------------------------

void RelayLink::close(std::uint8_t reason, LinkEvent::Kind kind, bool delete_files) {
    if (state_ == LinkState::Closed || state_ == LinkState::Failed) return;
    state_ = LinkState::Closed;
    if (kind != LinkEvent::Kind::NeedRejoin) {  // (NeedRejoin was emitted by the caller before the leave)
        LinkEvent ev;
        ev.kind = kind;
        ev.reason = reason;
        emit(ev);
    }
    if (delete_files) remove_files();
    // Bytes already received stay readable; nothing more is sent or read.
}

void RelayLink::on_gone(std::uint8_t reason) {
    if (reason == 7) {  // the relay restarts: the resume schedule is running
        if (state_ == LinkState::Closed || state_ == LinkState::Failed) return;
        state_ = LinkState::Reconnecting;
        LinkEvent ev;
        ev.kind = LinkEvent::Kind::Reconnecting;
        ev.reason = 7;
        emit(ev);
        return;
    }
    // Idle (4: we were not heard for a while) and replaced (5): the credential may still resume the place, so the files stay
    // (sweep_link_files removes them once it has expired).
    close(left_ ? 2 : reason, LinkEvent::Kind::Closed, left_ || (reason != 4 && reason != 5));
}

void RelayLink::on_welcome(std::uint8_t slot, bool resumed) {
    if (host_ ? slot != 0 : (slot < 1 || slot > kMaxGuestSlot)) {
        leave_now();
        fail("the relay gave an unexpected slot");
        return;
    }
    const bool was_reconnecting = state_ == LinkState::Reconnecting;
    slot_ = slot;
    welcomed_ = true;
    members_.clear();  // the PEERs that follow list who is there now
    pending_keyx_.clear();
    held_sess_.clear();  // (a new connection starts a new epoch anyway)
    last_sess_.clear();
    if (host_) {
        state_ = LinkState::Ready;
        if (resumed || e2e_restored_) {  // after any resume the host starts a new epoch (wire doc section 6) ...
            rekey_pending_ = true;
            // ... but not before the roster PEERs of the remembered guests are in (a rekey now would drop every one of them: the
            // epoch is made for the guests that are in members_), or a short deadline passed.
            roster_wait_ = true;
            roster_until_ = now_ + kRosterWaitMs;
        }
        if (recover_ && !recovering_) {
            recover_ = false;
            recovering_ = true;
            recovery_until_ = now_ + kHostRecoveryMs;
        }
    } else {
        state_ = fresh_sess_ ? LinkState::Ready : LinkState::Keying;
        keyx_now_ = true;
        if (guest_ && !guest_->has_session()) persist_e2e();  // the visit's X25519 key, on disk from the start
    }
    if (was_reconnecting) {
        LinkEvent ev;
        ev.kind = LinkEvent::Kind::Resumed;
        emit(ev);
    }
    if (host_ && !ready_reported_) {
        ready_reported_ = true;
        LinkEvent ev;
        ev.kind = LinkEvent::Kind::Ready;
        emit(ev);
    }
}

bool RelayLink::registered(std::uint8_t slot) const {
    if (!hoste_) return false;
    for (const GuestInfo& g : hoste_->guests())
        if (g.slot == slot) return true;
    return false;
}

void RelayLink::on_peer(std::uint8_t slot, std::uint8_t event, const Key32& hash) {
    if (event == 1) {  // joined
        auto bad = [&](const char* why) {
            LinkEvent ev;
            ev.kind = LinkEvent::Kind::Inconsistent;
            ev.slot = slot;
            ev.text = why;
            emit(ev);
        };
        // A slot outside 0..3, our own slot, or our own key under another slot cannot be a member of this room.
        const bool slot_ok = host_ ? (slot >= 1 && slot <= kMaxGuestSlot) : (slot <= kMaxGuestSlot && slot != slot_);
        if (!slot_ok) return bad("a slot that cannot be a member");
        if (ct_equal(hash.data(), own_hash_.data(), hash.size())) return bad("our own key under another slot");
        const auto old = members_.find(slot);
        if (old != members_.end()) {
            if (old->second.hash != hash) {  // a replace is PEER(replaced) first: this is two members for one slot
                old->second.conflict = true;
                old->second.keyed = false;
                if (host_ && registered(slot)) rekey_pending_ = true;
                return bad("a slot used by two members");
            }
            // The same member announced again (a re-attach): nothing new, but the host starts a new epoch for a keyed guest.
            if (host_ && registered(slot)) rekey_pending_ = true;
            if (!host_ && slot == 0) keyx_now_ = true;
            return;
        }
        for (const auto& kv : members_)
            if (kv.second.hash == hash) {
                Member dup;
                dup.hash = hash;
                dup.tag = tag_for(hash);
                dup.conflict = true;
                dup.tokens_at = now_;
                members_[slot] = dup;
                return bad("one key under two slots");
            }
        Member m;
        m.hash = hash;
        m.tag = (!host_ && slot == 0) ? host_tag_ : tag_for(hash);
        m.tokens_at = now_;
        Member& ref = members_[slot] = std::move(m);
        if (host_ || slot == 0) pin_ok(slot, ref);  // (pins are NOT written here: only an accepted KEYX/SESS pins)
        LinkEvent ev;
        ev.kind = LinkEvent::Kind::MemberJoined;
        ev.slot = slot;
        ev.tag = ref.tag;
        emit(ev);
        if (host_) {
            if (registered(slot)) rekey_pending_ = true;  // a re-attach of a guest we hold a key for
            const auto p = pending_keyx_.find(slot);
            if (p != pending_keyx_.end()) {
                Bytes body = std::move(p->second);
                pending_keyx_.erase(p);
                on_keyx(slot, body);
            }
        } else if (slot == 0) {
            keyx_now_ = true;
        }
    } else if (event >= 2 && event <= 5) {  // left, kicked, idle, replaced
        const auto it = members_.find(slot);
        LinkEvent ev;
        ev.kind = LinkEvent::Kind::MemberLeft;
        ev.slot = slot;
        ev.reason = event;
        if (it != members_.end()) ev.tag = it->second.tag;
        // A guest that is gone is rekeyed OUT: forgetting its key is not revocation, a new epoch without it is.
        if (host_ && registered(slot)) rekey_pending_ = true;
        members_.erase(slot);
        pending_keyx_.erase(slot);
        last_sess_.erase(slot);
        held_sess_.erase(slot);
        if (host_ && (event == 2 || event == 3)) {  // gone for good (idle and replaced may come back: keep their place)
            visits_.erase(slot);
            reset_seat(slot);
        }
        emit(ev);
    }
    // any other event code (a later protocol revision): nothing to do
}

void RelayLink::on_deliver(std::uint8_t from, const Bytes& body) {
    if (body.empty()) return;
    switch (body[0]) {
        case kTypeKeyx: on_keyx(from, body); break;
        case kTypeSess:
            if (!host_ && from == 0) on_sess(body);
            break;
        case kTypeApp: on_app(from, body); break;
        default: break;
    }
}

// ---- pins ------------------------------------------------------------------------------------------------------------------

void RelayLink::note_pins() {
    const std::string& e = d_.pins->last_error();
    if (!e.empty() && e != pins_error_seen_) {
        pins_error_seen_ = e;
        LinkEvent ev;
        ev.kind = LinkEvent::Kind::PinsError;
        ev.text = e;
        emit(ev);
    }
}

void RelayLink::pin_event(std::uint8_t slot, Member& m, LinkEvent::Kind kind, const std::string& why) {
    m.pin_blocked = true;
    m.keyed = false;
    if (m.pin_event) return;  // once per member, not on every KEYX retry
    m.pin_event = true;
    LinkEvent ev;
    ev.kind = kind;
    ev.slot = slot;
    ev.key_hash = m.hash;
    ev.tag = m.tag;
    ev.text = why;
    emit(ev);
}

// May this member be given (or give us) a session? Checks the tag and the pin WITHOUT writing anything.
bool RelayLink::pin_ok(std::uint8_t slot, Member& m) {
    m.pin_blocked = false;
    // The service may have learned the name after the PEER came (the answer that names them was still on its way): ask again.
    // Once a name is there the pin is checked for the first time: what "unknown player" reported before must not silence that.
    if (m.tag.empty() && !(m.tag = tag_for(m.hash)).empty()) m.pin_event = false;
    if (m.tag.empty() || !valid_tag(m.tag)) {
        pin_event(slot, m, LinkEvent::Kind::PinRefused, "unknown player");
        return false;
    }
    if (!host_ && slot == 0 && m.hash != host_hash_) {
        // The relay announced another key for the host than the one the join was made for (the service's hash or the pin): the relay
        // is not trusted to name the host's key, so nothing is sent to that key and nothing from it is taken.
        const bool pinned_tag = bool(d_.pins->pinned_hash(m.tag));
        pin_event(slot, m, pinned_tag ? LinkEvent::Kind::PinChanged : LinkEvent::Kind::PinRefused,
                  "the relay announced another key for the host than the one expected");
        return false;
    }
    const auto pinned = d_.pins->pinned_hash(m.tag);
    if (pinned) {
        if (*pinned != m.hash) {
            pin_event(slot, m, LinkEvent::Kind::PinChanged, "the key of this player changed");
            return false;
        }
    } else if (d_.pins->size() >= kMaxPins) {
        pin_event(slot, m, LinkEvent::Kind::PinRefused, "no room for another pin");
        return false;
    }
    m.pin_event = false;  // fine now: a later change is news again
    return true;
}

// ---- host ----------------------------------------------------------------------------------------------------------------

bool RelayLink::take_token(Member& m) {
    if (now_ < m.tokens_at) m.tokens_at = now_;
    m.tokens = std::min<std::uint64_t>(3000, m.tokens + (now_ - m.tokens_at));  // one token (1000) per second, three at most
    m.tokens_at = now_;
    if (m.tokens < 1000) return false;
    m.tokens -= 1000;
    return true;
}

void RelayLink::send_sess(std::uint8_t slot, const Bytes& body) {
    last_sess_[slot] = body;
    rsend(slot, body);
}

void RelayLink::rekey_all() {
    if (!hoste_) return;
    std::vector<GuestInfo> keep;
    for (const GuestInfo& g : hoste_->guests()) {
        const auto it = members_.find(g.slot);
        if (it != members_.end() && it->second.hash == g.key_hash && !it->second.blocked()) keep.push_back(g);
    }
    if (hoste_->cannot_rekey()) {
        LinkEvent ev;
        ev.kind = LinkEvent::Kind::CannotRekey;
        emit(ev);
        return;
    }
    const auto out = hoste_->rekey(keep);
    for (auto& [s, m] : members_) m.keyed = false;
    hold_sess(std::map<std::uint8_t, Bytes>(out.begin(), out.end()));
}

// The new epoch is on disk before any guest holds it: the SESS wait here until the E2E file was written (a failed write keeps them
// back and is retried every kPersistRetryMs; the PersistFailed event told the game).
void RelayLink::hold_sess(std::map<std::uint8_t, Bytes> sess) {
    held_sess_ = std::move(sess);  // (a newer epoch replaces what still waited for the older one)
    epoch_unsaved_ = true;         // (also with no guest to tell: the epoch itself must reach the disk)
    flush_sess();
}

void RelayLink::flush_sess() {
    if ((held_sess_.empty() && !epoch_unsaved_) || left_ || state_ == LinkState::Closed || state_ == LinkState::Failed) return;
    if (persist_failed_ && now_ < persist_retry_at_) return;
    if (!persist_e2e()) return;
    epoch_unsaved_ = false;
    std::map<std::uint8_t, Bytes> sess;
    sess.swap(held_sess_);
    for (const auto& [slot, body] : sess) {
        const auto it = members_.find(slot);
        if (it == members_.end()) continue;  // (gone meanwhile)
        if (it->second.blocked()) continue;  // (pin refused, inconsistent or kicked meanwhile: a held SESS must not re-key it)
        send_sess(slot, body);
        it->second.keyed = true;
    }
}

void RelayLink::reset_seat(std::uint8_t slot) {
    if (!d_.seat_reset) return;  // (no seats behind the slots: what was received is still the caller's)
    inbox_.erase(std::remove_if(inbox_.begin(), inbox_.end(), [&](const auto& p) { return p.first == slot; }), inbox_.end());
    d_.seat_reset(slot);
}

void RelayLink::process_pending_keyx() {
    std::map<std::uint8_t, Bytes> todo;
    todo.swap(pending_keyx_);
    for (auto& [slot, body] : todo) on_keyx(slot, body);
}

void RelayLink::on_keyx(std::uint8_t from, const Bytes& body) {
    if (!host_ || !hoste_ || from < 1 || from > kMaxGuestSlot) return;
    if (body.size() != kKeyxLen) return;
    if (recovering_) {  // the epochs of the guests' APP packets come in first (they are noted in on_app)
        pending_keyx_[from] = body;
        return;
    }
    const auto it = members_.find(from);
    if (it == members_.end()) {  // its PEER has not arrived yet: keep the newest KEYX of this slot for a moment
        pending_keyx_[from] = body;
        return;
    }
    Member& m = it->second;
    if (m.conflict || m.kicked) return;
    if (!take_token(m)) {
        stats_.keyx_limited++;
        return;
    }
    if (!pin_ok(from, m)) return;
    Key32 key;
    std::memcpy(key.data(), &body[1], 32);
    if (key_hash_of(key) != m.hash) return;  // not the key the relay announced for this slot
    const auto pinned = d_.pins->pinned(m.tag);
    Status st = Status::Rejected;
    const Bytes mine = hoste_->on_keyx(body, from, m.hash, pinned, &st);
    if (st == Status::CannotRekey) {
        LinkEvent ev;
        ev.kind = LinkEvent::Kind::CannotRekey;
        emit(ev);
        return;
    }
    if (mine.empty()) return;
    // Accepted: only now is the key pinned. A pin that cannot be made (changed meanwhile, file full) means NO SESS for this guest:
    // the epoch that on_keyx started is thrown away by rekeying without it.
    const Pins::PinResult r = d_.pins->check(m.tag, key);
    note_pins();
    if (r != Pins::PinResult::New && r != Pins::PinResult::Same) {
        pin_event(from, m, r == Pins::PinResult::Changed ? LinkEvent::Kind::PinChanged : LinkEvent::Kind::PinRefused, "the pin was refused");
        hoste_->take_other_sess();  // (discarded: they carry an epoch that includes this guest)
        rekey_pending_ = true;
        return;
    }
    Key32 x;
    std::memcpy(x.data(), &body[33], 32);  // (KEYX: type, identity key 32, X25519 key 32, signature 64)
    const auto visit = visits_.find(from);
    if (visit == visits_.end() || visit->second != x) {  // another visit than the one this slot's messages belonged to
        visits_[from] = x;
        reset_seat(from);
    }
    const auto others = hoste_->take_other_sess();
    for (auto& [s, mm] : members_) mm.keyed = false;
    std::map<std::uint8_t, Bytes> sess(others.begin(), others.end());  // ALL of them: the other guests need the new key too
    sess[from] = mine;
    hold_sess(std::move(sess));
}

void RelayLink::on_app(std::uint8_t from, const Bytes& body) {
    if (body.size() < 1 + 4 + 8 + 16) {
        stats_.app_bad++;
        return;
    }
    if (host_) {
        if (!hoste_ || from < 1 || from > kMaxGuestSlot) return;
        if (recovering_) {  // a restarted host learns the epochs its guests hold from their (unauthenticated) APP headers
            hoste_->note_guest_epoch(get32(&body[1]));
            return;
        }
        const auto it = members_.find(from);
        if (it == members_.end() || !it->second.keyed) return;
        auto plain = hoste_->open_app(body, from);
        if (plain) {
            if (inbox_.size() >= kMaxInbox) {
                stats_.inbox_dropped++;
                return;
            }
            stats_.app_in++;
            inbox_.emplace_back(from, std::move(*plain));
            return;
        }
        stats_.app_bad++;
        // A guest that still sends under an older epoch missed our SESS: send the last one again (at most twice a second).
        if (get32(&body[1]) < hoste_->epoch() && last_sess_.count(from) && now_ >= it->second.resent_at + 500) {
            it->second.resent_at = now_;
            stats_.sess_resent++;
            rsend(from, last_sess_[from]);
        }
    } else {
        if (!guest_ || from != 0 || !fresh_sess_) return;  // (after a restart nothing is read until a newer SESS arrived)
        auto plain = guest_->open_app(body, 0);
        if (!plain) {
            stats_.app_bad++;
            return;
        }
        if (inbox_.size() >= kMaxInbox) {
            stats_.inbox_dropped++;
            return;
        }
        stats_.app_in++;
        inbox_.emplace_back(0, std::move(*plain));
    }
}

// ---- guest ---------------------------------------------------------------------------------------------------------------

void RelayLink::send_keyx() {
    if (!guest_) return;
    if (!keyx_started_) {
        keyx_started_ = true;
        keyx_first_ = now_;
    }
    keyx_next_ = now_ + kKeyxRetryMs;
    rsend(0, guest_->keyx());
}

void RelayLink::on_sess(const Bytes& body) {
    const auto it = members_.find(0);
    if (!guest_ || it == members_.end() || it->second.conflict || body.size() != kSessLen) return;
    Member& host = it->second;
    if (!pin_ok(0, host)) return;
    Key32 key;
    std::memcpy(key.data(), &body[5], 32);
    const auto pinned = d_.pins->pinned(host.tag);
    const Status st = guest_->on_sess(body, host.hash, pinned);
    if (st != Status::Taken) return;  // Ignored (not newer) or Rejected: nothing changed
    const Pins::PinResult r = d_.pins->check(host.tag, key);
    note_pins();
    if (r != Pins::PinResult::New && r != Pins::PinResult::Same) {
        pin_event(0, host, r == Pins::PinResult::Changed ? LinkEvent::Kind::PinChanged : LinkEvent::Kind::PinRefused, "the pin was refused");
        leave_now();
        left_ = true;
        close(0, LinkEvent::Kind::Closed, true);
        return;
    }
    fresh_sess_ = true;
    state_ = LinkState::Ready;
    persist_e2e();  // the key and epoch on disk before the first packet; the counter mark comes with it
    if (!ready_reported_) {
        ready_reported_ = true;
        LinkEvent ev;
        ev.kind = LinkEvent::Kind::Ready;
        emit(ev);
    }
}

// ---- carrier -------------------------------------------------------------------------------------------------------------

bool RelayLink::send(std::uint64_t peer, const Bytes& message) {
    if (state_ != LinkState::Ready || left_ || !relay_->connected()) return false;
    if (message.size() > kMaxPayload) {
        stats_.oversize_rejected++;
        return false;
    }
    std::uint8_t to = 0;
    if (host_) {
        if (!hoste_ || peer < 1 || peer > kMaxGuestSlot) return false;
        const auto it = members_.find(std::uint8_t(peer));
        if (it == members_.end() || !it->second.keyed || it->second.blocked()) return false;
        to = std::uint8_t(peer);
    } else if (peer != 0 || !guest_ || !fresh_sess_) {
        return false;
    }
    if (persist_failed_ && now_ < persist_retry_at_) return false;
    // The counter mark goes to disk BEFORE the packet that needs it is sealed (and so before it can leave).
    if (host_ ? hoste_->needs_counter_mark() : guest_->needs_counter_mark())
        if (!persist_e2e()) return false;
    const std::optional<Bytes> sealed = host_ ? hoste_->seal_app(message, 0) : guest_->seal_app(message, slot_);
    if (!sealed) return false;
    if (!rsend(to, *sealed)) return false;
    have_sent_ = true;
    last_send_ms_ = now_;
    stats_.app_out++;
    // The relay client takes no `now` in send(): poll it here, as its header says every caller must.
    const std::vector<Bytes> out = relay_->poll(now_);
    for (const Bytes& d : out) sock_->send_to(relay_ep_, d.data(), d.size());
    return true;
}

bool RelayLink::receive(std::uint64_t& peer, Bytes& message) {
    if (inbox_.empty()) pump();
    if (inbox_.empty()) return false;
    peer = inbox_.front().first;
    message = std::move(inbox_.front().second);
    inbox_.pop_front();
    return true;
}

bool RelayLink::kick(std::uint8_t slot) {
    if (!host_ || state_ != LinkState::Ready || left_) return false;
    const auto it = members_.find(slot);
    if (it == members_.end() || slot == 0) return false;
    if (!relay_->kick(slot)) return false;
    it->second.kicked = true;
    it->second.keyed = false;
    pending_keyx_.erase(slot);
    last_sess_.erase(slot);
    held_sess_.erase(slot);  // (a SESS held back by a failed E2E write must not re-key the kicked guest)
    persist_relay();  // the kicked list is on disk before the relay has answered
    rekey_pending_ = true;
    reconcile();  // a new epoch WITHOUT the guest, now
    dirty_ = true;
    step();
    return true;
}

bool RelayLink::report(std::uint8_t slot) {
    const auto it = members_.find(slot);
    if (it == members_.end() || it->second.tag.empty()) return false;
    LinkEvent ev;
    ev.kind = LinkEvent::Kind::Report;
    ev.slot = slot;
    ev.tag = it->second.tag;
    emit(ev);
    return true;
}

bool RelayLink::transfer() {
    if (!host_ || state_ != LinkState::Ready || left_ || !relay_->transfer()) return false;
    flush_out();
    return true;
}

bool RelayLink::leave() {
    if (state_ == LinkState::Failed || state_ == LinkState::Closed || left_ || !relay_) return false;
    left_ = true;
    remove_files();  // a clean leave: nothing to resume
    const bool ok = relay_->leave();
    send_leave();
    step();
    return ok;
}

// ---- files ---------------------------------------------------------------------------------------------------------------

bool RelayLink::persist_e2e() {
    if (left_ || state_ == LinkState::Closed || state_ == LinkState::Failed) return false;
    if (host_ ? !hoste_ : !guest_) return false;
    Blob b = host_ ? hoste_->save() : guest_->save();
    std::string err;
    if (!write_atomic(e2e_path_, b.bytes, true, &err)) {
        sodium_memzero(b.bytes.data(), b.bytes.size());
        stats_.e2e_failures++;
        persist_retry_at_ = now_ + kPersistRetryMs;
        if (!persist_failed_) {
            persist_failed_ = true;
            LinkEvent ev;
            ev.kind = LinkEvent::Kind::PersistFailed;
            ev.text = "the session file could not be written";  // (the system's reason may name a path: not passed on)
            emit(ev);
        }
        return false;
    }
    persist_failed_ = false;
    stats_.e2e_writes++;
    if (host_) hoste_->counter_mark_written(b.mark);
    else guest_->counter_mark_written(b.mark);
    sodium_memzero(b.bytes.data(), b.bytes.size());
    return true;
}

void RelayLink::persist_relay() {
    if (left_ || state_ == LinkState::Closed || state_ == LinkState::Failed || !relay_) return;
    const Credential c = relay_->newest_credential();
    if (c.bytes48.size() != kCredentialLen || c.roster100.size() != kRosterLen) return;
    Bytes f(kRelayMagic, kRelayMagic + 4);
    f.push_back(1);
    f.push_back(host_ ? 2 : 1);
    f.push_back(slot_);
    const std::vector<Key32>& kicked = relay_->kicked_hashes();
    const std::size_t n = std::min(kicked.size(), kKickedMax);
    f.push_back(std::uint8_t(n));
    f.insert(f.end(), c.bytes48.begin(), c.bytes48.end());
    f.insert(f.end(), c.roster100.begin(), c.roster100.end());
    for (std::size_t i = 0; i < kKickedMax; i++) {
        if (i < n) f.insert(f.end(), kicked[kicked.size() - n + i].begin(), kicked[kicked.size() - n + i].end());
        else f.insert(f.end(), 32, 0);
    }
    const std::uint32_t crc = crc32(f.data(), f.size());
    for (int i = 3; i >= 0; i--) f.push_back(std::uint8_t(crc >> (8 * i)));
    write_atomic(relay_path_, f, true);  // (a failure here only costs the restart path; the live session does not need it)
    sodium_memzero(f.data(), f.size());
}

void RelayLink::remove_files() {
    std::error_code ec;
    std::filesystem::remove(e2e_path_, ec);
    std::filesystem::remove(relay_path_, ec);
}

bool RelayLink::load_relay_file(Credential& cred, std::vector<Key32>& kicked) {
    Bytes f;
    if (!read_file(relay_path_, f, 4096) || f.size() != kRelayFileLen) return false;
    if (std::memcmp(f.data(), kRelayMagic, 4) != 0 || f[4] != 1 || f[5] != (host_ ? 2 : 1)) return false;
    if (crc32(f.data(), f.size() - 4) != get32(&f[f.size() - 4])) return false;
    const std::size_t n = f[7];
    if (n > kKickedMax) return false;
    const Bytes c48(f.begin() + 8, f.begin() + 8 + kCredentialLen);
    const Bytes roster(f.begin() + 8 + kCredentialLen, f.begin() + 8 + kCredentialLen + kRosterLen);
    Credential c;
    if (!parse_credential(c48, roster, c) || c.slot != f[6] || (host_ ? c.slot != 0 : c.slot == 0)) return false;
    kicked.clear();
    for (std::size_t i = 0; i < n; i++) {
        Key32 k;
        std::memcpy(k.data(), &f[8 + kCredentialLen + kRosterLen + i * 32], 32);
        kicked.push_back(k);
    }
    cred = c;
    sodium_memzero(f.data(), f.size());
    return true;
}

bool RelayLink::load_host_blob(bool& damaged) {
    std::error_code ec;
    if (!std::filesystem::exists(e2e_path_, ec)) return false;
    Blob b;
    if (!read_file(e2e_path_, b.bytes, 4096)) {
        damaged = true;
        return false;
    }
    auto h = HostE2E::restore(b, d_.identity, *rng_);
    sodium_memzero(b.bytes.data(), b.bytes.size());
    if (!h) {
        damaged = true;
        return false;
    }
    hoste_.emplace(std::move(*h));
    return true;
}

bool RelayLink::load_guest_blob() {
    std::error_code ec;
    if (!std::filesystem::exists(e2e_path_, ec)) return false;
    Blob b;
    if (!read_file(e2e_path_, b.bytes, 4096)) return false;
    auto g = GuestE2E::restore(b, d_.identity, *rng_, *clock_);
    sodium_memzero(b.bytes.data(), b.bytes.size());
    if (!g) return false;
    guest_.emplace(std::move(*g));
    return true;
}

void sweep_link_files(const std::filesystem::path& dir, std::uint64_t now_server_ms) {
    namespace fs = std::filesystem;
    constexpr auto kOld = std::chrono::minutes(10);  // the life of a resume credential
    std::error_code ec;
    std::vector<fs::path> files;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_regular_file(ec)) files.push_back(it->path());
    const auto old = [&](const fs::path& p) {
        std::error_code e;
        const auto t = fs::last_write_time(p, e);
        return !e && fs::file_time_type::clock::now() - t > kOld;
    };
    const auto starts = [](const std::string& s, const char* with) { return s.rfind(with, 0) == 0; };
    for (const fs::path& p : files) {
        const auto u8 = p.filename().u8string();
        const std::string name(u8.begin(), u8.end());
        const bool e2e = starts(name, "online_e2e_"), relay = starts(name, "online_relay_");
        if ((starts(name, "online_") || starts(name, "pins.json")) && name.find(".tmp") != std::string::npos) {
            if (old(p)) fs::remove(p, ec);
            continue;
        }
        if (p.extension() != ".bin" || (!e2e && !relay)) continue;
        if (relay) {
            Bytes f;
            Credential c;
            const bool good = read_file(p, f, 4096) && f.size() == kRelayFileLen &&
                              std::memcmp(f.data(), kRelayMagic, 4) == 0 && crc32(f.data(), f.size() - 4) == get32(&f[f.size() - 4]) &&
                              parse_credential(Bytes(f.begin() + 8, f.begin() + 8 + kCredentialLen),
                                               Bytes(f.begin() + 8 + kCredentialLen, f.begin() + 8 + kCredentialLen + kRosterLen), c);
            sodium_memzero(f.data(), f.size());
            if (good ? c.expiry_ms > now_server_ms : !old(p)) continue;
            fs::remove(p, ec);
            fs::remove(dir / ("online_e2e_" + name.substr(13)), ec);  // (13: "online_relay_")
        } else if (!fs::exists(dir / ("online_relay_" + name.substr(11)), ec) && old(p)) {  // (11: "online_e2e_")
            fs::remove(p, ec);
        }
    }
}

}  // namespace skyonline
