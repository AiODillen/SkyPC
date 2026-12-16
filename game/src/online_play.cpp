// Playing through the online service; see online_play.hpp. Never log anything from here: tickets, keys, payloads.
#include "online_play.hpp"

#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#include "skyonline/env.hpp"
#include "skyonline/wire.hpp"

namespace online_play {

using skyonline::Command;
using skyonline::Endpoint;
using skyonline::Key32;
using skyonline::LinkEvent;
using skyonline::LinkState;
using skyonline::RelayLink;
using skyonline::RoomGrant;
using skyonline::Service;

namespace {

constexpr std::uint64_t kTicketLifeMs = 30000;  // wire doc 2.7
constexpr std::size_t kMaxNotes = 16;

// The relay's name, looked up off the game thread.
struct Lookup {
    std::atomic<bool> done{false};
    bool ok = false;
    Endpoint endpoint;
};

// What a Session's carrier points at: it outlives the Play's interest in the link.
struct Wire {
    std::shared_ptr<RelayLink> link;
    std::deque<std::uint64_t> gone;  // seats to drop (netplay::Session::Carrier::gone)
    bool new_visitor = false;        // a guest was keyed: the relay's reserve for what is about to be sent
};

std::string who(const std::string& tag) { return tag.empty() ? std::string("A player") : tag; }

std::string hex(const Key32& h, std::size_t bytes) {
    static const char* const digits = "0123456789abcdef";
    std::string s;
    for (std::size_t i = 0; i < bytes; i++) s += digits[h[i] >> 4], s += digits[h[i] & 15];
    return s;
}

}  // namespace

struct Play::Impl {
    std::shared_ptr<Service> service;  // of the current visit, else the newest one seen
    std::filesystem::path dir;
    std::shared_ptr<Wire> wire;  // null: no visit
    std::uint64_t visits = 0, visit = 0;
    bool hosting = false, over = false, lost_relay = false;
    std::string room, host_tag;
    std::vector<Note> notes;

    std::string relay;
    std::shared_ptr<Lookup> lookup;
    std::optional<RoomGrant> waiting;  // until the relay's address is known
    std::uint64_t waiting_since = 0;
    std::filesystem::path swept;

    static std::uint64_t steady_ms() {
        using namespace std::chrono;
        return std::uint64_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
    }

    void note(std::string title, std::string text, bool bad = false) {
        if (notes.size() >= kMaxNotes) notes.erase(notes.begin());
        notes.push_back({std::move(title), std::move(text), bad});
    }

    void look_up() {
        lookup = std::make_shared<Lookup>();
        if (skyonline::parse_endpoint_literal(relay, lookup->endpoint)) {
            lookup->ok = true;
            lookup->done = true;
            return;
        }
        std::thread([l = lookup, name = relay] {  // (getaddrinfo: seconds, sometimes)
            l->ok = skyonline::system_resolver()(name, l->endpoint);
            l->done = true;
        }).detach();
    }

    // Forgets the link; `leave`: says goodbye first (LEAVE, files deleted, a hosted room closed).
    void end_visit(bool leave) {
        if (!wire) return;
        if (leave && wire->link) {
            wire->link->leave();
            if (hosting && service) service->post(Command::host_room_closed());
        }
        wire->link.reset();
        wire->gone.clear();
        wire.reset();
        visit = 0;
        hosting = over = lost_relay = false;
        room.clear(), host_tag.clear();
    }

    skyonline::LinkDeps deps(const std::shared_ptr<Wire>& w) {
        skyonline::LinkDeps d;
        d.identity = identity;
        d.pins = service->pins();
        const std::shared_ptr<Service> svc = service;  // (the link keeps it, and its pins, alive)
        d.tag_of = [svc](const Key32& h) {
            std::string tag = svc->tag_of(h);  // what the server named; after a restart, only the pins know
            return tag.empty() && svc->pins() ? svc->pins()->tag_by_hash(h) : tag;
        };
        d.relay = relay;
        d.relay_endpoint = lookup->endpoint;
        d.dir = dir;
        d.room = room;
        d.server_ms = [svc] { return svc->server_now_ms(); };
        d.seat_reset = [w = std::weak_ptr<Wire>(w)](std::uint8_t slot) {
            if (const auto held = w.lock()) held->gone.push_back(slot), held->new_visitor = true;
        };
        return d;
    }
    skyonline::Ed25519Keys identity;  // the player's key, read from the data folder for each new visit

    bool load_identity() {
        std::string error;
        auto id = skyonline::Identity::load(dir, error);  // (there is one: the service got a ticket with it)
        if (!id) return false;
        identity = id->keys();
        return true;
    }

    // A ticket from the service.
    void use(const RoomGrant& g) {
        skyonline::Pins* pins = service->pins();
        const bool host = g.kind == RoomGrant::Kind::Host;
        const bool alive = wire && wire->link && !over;
        // Nothing takes a guest out of the game they are in (the service declines too; this is the ticket already on its way).
        if (alive && !hosting && wire->link->state() != LinkState::Closed)
            return note("Online play", "You are in someone's game: leave it before joining or opening another.", true);
        std::string tag;
        if (host) {
            if (alive && hosting && room == g.room && wire->link->state() != LinkState::Closed) return;  // already there
            if (alive && hosting && room != g.room && !wire->link->members().empty()) {
                note("Online play", "Players are still in your game, and this new room does not have them. Open your game again after they have left.", true);
                return;
            }
        } else {
            if (!g.host_key_hash) return note("Cannot join", "The server did not say which key the host has.", true);
            tag = g.host_tag;
            if (tag.empty() && pins) tag = pins->tag_by_hash(*g.host_key_hash);
            if (!skyonline::valid_tag(tag)) return note("Cannot join", "The server did not name the host of this game.", true);
            const auto pinned = pins ? pins->pinned_hash(tag) : std::nullopt;
            if (pinned && *pinned != *g.host_key_hash) {
                service->note_peer_hash(tag, *g.host_key_hash);
                return note("Cannot join", tag + "'s identity key changed. See the Online window; accept it there and join again.", true);
            }
        }
        if (!load_identity()) return note("Online play", "The account key on this computer cannot be read.", true);
        const bool same_room = host && wire && hosting && room == g.room;  // a new link for the room the session is in
        if (!same_room) {
            end_visit(true);
            wire = std::make_shared<Wire>();
            visit = ++visits;
            hosting = host;
            // (a guest's join_accepted names no room: the host's key names the files, the same at every visit)
            room = !g.room.empty() ? g.room : "host_" + hex(*g.host_key_hash, 16);
            host_tag = tag;
        }
        over = lost_relay = false;
        wire->link = host ? RelayLink::host(deps(wire), g.ticket) : RelayLink::join(deps(wire), g.ticket, tag, g.host_key_hash);
        sodium_wipe();
        if (wire->link->state() == LinkState::Failed) {
            note("Online play", "Cannot connect: " + wire->link->error() + ".", true);
            over = true;
            if (host) service->post(Command::remove_listing());
        }
    }
    void sodium_wipe() { identity.secret.fill(0); }

    void on_event(const LinkEvent& e) {
        using K = LinkEvent::Kind;
        const bool host = hosting;
        switch (e.kind) {
        case K::Ready:
            if (!host) note("Connected", "You are connected to " + who(host_tag) + "'s game.");
            break;
        case K::MemberJoined:
            if (host && !e.tag.empty()) note("Joining", e.tag + " is joining your game.");
            break;
        case K::MemberLeft:
            if (e.reason == 2) note("Online play", who(e.tag) + " left.");
            if (e.reason == 3) note("Online play", who(e.tag) + " was removed.");
            if (e.reason == 4) note("Online play", who(e.tag) + " lost the connection.");
            break;
        case K::PinChanged:
        case K::PinRefused:
            if (!host && e.slot == 0) {  // nothing will ever come from a host that is not let in: leave
                note("Cannot join", "The host's key is not the expected one. You have left the game.", true);
                if (wire->link) wire->link->leave();
                over = true;
            } else if (!e.tag.empty()) {
                if (e.kind == K::PinChanged) {
                    service->note_peer_hash(e.tag, e.key_hash);
                    note("Identity changed", e.tag + "'s identity key changed. They cannot play until you accept it in the Online window.", true);
                } else {
                    note("Online play", e.tag + " cannot play: " + e.text + ".", true);
                }
            }
            break;
        case K::PinsReset: note("Online play", "The saved player keys were damaged: every player is new again.", true); break;
        case K::PinsError: note("Online play", e.text, true); break;
        case K::Inconsistent: break;
        case K::Reconnecting:
            if (!lost_relay) note("Connection lost", "Reconnecting to the relay...");
            lost_relay = true;
            break;
        case K::Resumed:
            lost_relay = false;
            note("Online play", "Reconnected.");
            break;
        case K::Drain: note("Online play", "The relay restarts shortly. The game goes on by itself."); break;
        case K::NeedNewTicket:
            if (!host) {
                note("Cannot join", "The connection was not made. Ask to join again.", true), over = true;
            } else if (service->snapshot().own_listing_id.empty()) {
                // A room made for an invitation has no listing to ask a new ticket with.
                note("Online play", "Your room could not be connected. Invite again.", true), over = true;
            } else {
                service->post(Command::renew_host_ticket());  // (a new link for the same room follows)
            }
            break;
        case K::NeedRejoin:
            note("Online play", "The connection to the host was lost. Join again.", true);
            over = true;
            break;
        case K::ResumeFailed:
            note("Online play", host ? "The relay could not be reached again. Your room is closed, and your game is off the list."
                                     : "The relay could not be reached again. Join again.", true);
            over = true;
            break;
        case K::Unreachable:
            note("Online play", host ? "The relay does not answer. Your game is off the list." : "The relay does not answer.", true);
            over = true;
            break;
        case K::Closed:
            if (!over)
                note("Online play", e.reason == 3 ? "The host removed you." : e.reason == 6 ? "The game was closed." : "The connection to the game ended.", e.reason != 6);
            over = true;
            break;
        case K::CannotRekey:
            note("Online play", "This room is used up. Open your game again.", true);
            if (wire->link) wire->link->leave();
            over = true;
            break;
        case K::PersistFailed: note("Online play", "The session file could not be written.", true); break;
        case K::Report: break;  // (the Online window reports by tag itself)
        }
        if (over && host && service) service->post(Command::host_room_closed());
        if (host && service && closes_listing(e.kind)) service->post(Command::remove_listing());
    }
};

Play::Play() : impl_(std::make_unique<Impl>()) {}
Play::~Play() { shutdown(); }

void Play::tick(const std::shared_ptr<Service>& service, const std::string& relay, const std::filesystem::path& dir) {
    Impl& s = *impl_;
    struct Tell {  // (on every way out: the service takes nobody in while the player is someone's guest)
        Play& play;
        const std::shared_ptr<Service>& service;
        ~Tell() {
            if (!service) return;
            service->set_guest(play.guest());
            service->set_hosting_players(play.hosting() && !play.members().empty());
        }
    } tell{*this, service};
    if (service != s.service) {
        s.end_visit(true);
        s.waiting.reset();
        s.service = service;
    }
    if (!service) return;
    s.dir = dir;
    if (relay != s.relay) {
        s.relay = relay;
        s.lookup.reset();
        if (!relay.empty()) s.look_up();
    }
    if (s.swept != dir && !s.wire && service->snapshot().state == skyonline::ServiceState::Online) {
        s.swept = dir;  // (once, with the server's clock known)
        skyonline::sweep_link_files(dir, std::uint64_t(service->server_now_ms()));
    }
    for (RoomGrant& g : service->take_grants()) {
        if (s.relay.empty()) {
            s.note("Online play", "No relay server is set (Online window, Settings).", true);
            continue;
        }
        if (s.lookup && s.lookup->done && !s.lookup->ok) s.look_up();  // (the name may resolve by now)
        s.waiting = std::move(g);
        s.waiting_since = Impl::steady_ms();
    }
    if (s.waiting && s.lookup && s.lookup->done) {
        if (s.lookup->ok) s.use(*s.waiting);
        else s.note("Online play", "Cannot resolve the relay server's address (IPv4 only).", true);
        s.waiting.reset();
    } else if (s.waiting && Impl::steady_ms() - s.waiting_since > kTicketLifeMs) {
        s.waiting.reset();
        s.note("Online play", "The relay server's address took too long to look up.", true);
    }
    if (!s.wire || !s.wire->link) return;
    s.wire->link->pump();
    for (const LinkEvent& e : s.wire->link->take_events()) {
        if (!s.wire) break;
        s.on_event(e);
    }
    if (!s.wire || !s.wire->link) return;
    const LinkState state = s.wire->link->state();
    if (state == LinkState::Failed) s.over = true;
    if (s.wire->new_visitor && s.hosting && state == LinkState::Ready) {
        s.wire->new_visitor = false;
        s.wire->link->transfer();
    }
}

std::uint64_t Play::visit() const { return impl_->visit; }
bool Play::hosting() const { return impl_->wire && impl_->hosting; }
bool Play::ready() const { return impl_->wire && impl_->wire->link && impl_->wire->link->state() == LinkState::Ready; }
bool Play::over() const { return impl_->wire && impl_->over; }
bool Play::guest() const { return impl_->wire && !impl_->hosting && !impl_->over; }
const std::string& Play::host_tag() const { return impl_->host_tag; }

netplay::Session::Carrier Play::carrier() const {
    netplay::Session::Carrier c;
    const std::shared_ptr<Wire> w = impl_->wire;
    c.send = [w](std::uint64_t peer, const netplay::Bytes& d) {
        if (w && w->link) w->link->send(peer, d);
    };
    c.receive = [w](std::uint64_t& peer, netplay::Bytes& d) { return w && w->link && w->link->receive(peer, d); };
    c.gone = [w](std::uint64_t& peer) {
        if (!w || w->gone.empty()) return false;
        peer = w->gone.front();
        w->gone.pop_front();
        return true;
    };
    return c;
}

std::vector<skyonline::MemberInfo> Play::members() const {
    const Impl& s = *impl_;
    if (!s.wire || !s.wire->link || s.over) return {};
    auto v = s.wire->link->members();
    for (auto& m : v) {
        if (m.tag.empty() && s.service) m.tag = s.service->tag_of(m.key_hash);
        if (m.tag.empty() && s.service && s.service->pins()) m.tag = s.service->pins()->tag_by_hash(m.key_hash);
    }
    return v;
}

bool Play::kick(std::uint8_t slot) { return impl_->wire && impl_->wire->link && impl_->wire->link->kick(slot); }

void Play::before_big_send() {
    if (impl_->wire && impl_->wire->link && impl_->hosting) impl_->wire->link->transfer();
}

void Play::leave() { impl_->end_visit(true); }
void Play::drop() { impl_->end_visit(false); }
void Play::shutdown() {
    impl_->waiting.reset();
    impl_->end_visit(true);
}

std::vector<Note> Play::take_notes() {
    std::vector<Note> out;
    out.swap(impl_->notes);
    return out;
}

}  // namespace online_play
