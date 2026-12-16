#include "netplay_session.hpp"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <chrono>
#include <cstdlib>
#include <thread>

namespace netplay {
namespace {

#ifdef _WIN32
using Socket = SOCKET;
const Socket kNoSocket = INVALID_SOCKET;
void close_socket(Socket s) { closesocket(s); }
#else
using Socket = int;
const Socket kNoSocket = -1;
void close_socket(Socket s) { close(s); }
#endif

std::uint64_t now_ms() {
    using namespace std::chrono;
    return std::uint64_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count()) + 1;  // (never 0)
}

// An IPv4 address and port as one number (netplay::Host's peer id).
std::uint64_t peer_of(const sockaddr_in& a) { return std::uint64_t(ntohl(a.sin_addr.s_addr)) << 16 | ntohs(a.sin_port); }
sockaddr_in address_of(std::uint64_t peer) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(std::uint32_t(peer >> 16));
    a.sin_port = htons(std::uint16_t(peer));
    return a;
}

Socket open_udp(std::uint16_t port) {
#ifdef _WIN32
    WSADATA wsa;
    static const bool started = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    if (!started) return kNoSocket;
#endif
    const Socket s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == kNoSocket) return kNoSocket;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons(port);
    if (bind(s, reinterpret_cast<const sockaddr*>(&a), sizeof a) != 0) {
        close_socket(s);
        return kNoSocket;
    }
    const int buffer = 1 << 20;  // (the save arrives as a burst)
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&buffer), sizeof buffer);
    return s;
}

bool readable(Socket s, int ms) {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    timeval t{ms / 1000, (ms % 1000) * 1000};
    return select(int(s) + 1, &set, nullptr, nullptr, &t) > 0;
}

bool resolve(const std::string& address, std::uint64_t& peer) {
    const auto colon = address.rfind(':');
    if (colon == std::string::npos) return false;
    const std::string name = address.substr(0, colon), port = address.substr(colon + 1);
    if (std::atoi(port.c_str()) <= 0 || std::atoi(port.c_str()) > 65535) return false;
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(name.c_str(), port.c_str(), &hints, &found) != 0 || !found) return false;
    peer = peer_of(*reinterpret_cast<const sockaddr_in*>(found->ai_addr));
    freeaddrinfo(found);
    return true;
}

}  // namespace

struct Session::Impl {
    Socket socket = kNoSocket;
    std::unique_ptr<Host> host;
    std::unique_ptr<Client> client;
    std::uint64_t host_peer = 0;  // guest: where the host is
    std::string error;
    Start no_start;
    Carrier carrier;  // instead of the socket
    Bytes character;  // joining(): what ready() sends
    bool ready_sent = false;

    ~Impl() {
        if (socket != kNoSocket) close_socket(socket);
    }
    void put(std::uint64_t peer, const Bytes& d) {
        if (carrier.send) return carrier.send(peer, d);
        const sockaddr_in a = address_of(peer);
        sendto(socket, reinterpret_cast<const char*>(d.data()), int(d.size()), 0, reinterpret_cast<const sockaddr*>(&a), sizeof a);
    }
    // Takes what has arrived (waiting up to `wait_ms` for the first datagram) and sends what is due.
    void pump(int wait_ms) {
        std::uint8_t buffer[2048];
        if (carrier.receive) {
            std::uint64_t peer = 0;
            Bytes d;
            bool any = false;
            const auto drop_gone = [&] {
                std::uint64_t who = 0;
                while (host && carrier.gone && carrier.gone(who)) host->forget(who);
            };
            drop_gone();
            for (int i = 0; i < 512 && carrier.receive(peer, d); i++, any = true) {
                drop_gone();  // (receive may have learned it: what it returns belongs to whoever came instead)
                if (host)
                    host->receive(peer, d.data(), d.size(), now_ms());
                else if (client)
                    client->receive(d.data(), d.size(), now_ms());
            }
            drop_gone();
            if (!any && wait_ms) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        for (int i = 0; !carrier.send && i < 512 && readable(socket, i ? 0 : wait_ms); i++) {
            sockaddr_in from{};
            socklen_t size = sizeof from;
            const auto n = recvfrom(socket, reinterpret_cast<char*>(buffer), sizeof buffer, 0, reinterpret_cast<sockaddr*>(&from), &size);
            if (n <= 0) break;  // (Windows reports an unreachable peer here; the link's timeout deals with it)
            if (host)
                host->receive(peer_of(from), buffer, std::size_t(n), now_ms());
            else if (client && peer_of(from) == host_peer)
                client->receive(buffer, std::size_t(n), now_ms());
        }
        if (host)
            for (const auto& [peer, d] : host->flush(now_ms())) put(peer, d);
        else if (client)
            for (const Bytes& d : client->flush(now_ms())) put(host_peer, d);
    }
    // Pumps until `done` or the deadline (0: none) or `idle` gives up.
    template <class F>
    bool wait(F done, std::uint64_t deadline, const Idle& idle) {
        std::uint64_t idled = now_ms();
        for (;;) {
            pump(0);
            if (done()) return true;
            if (client && !client->error().empty()) return false;
            const std::uint64_t now = now_ms();
            if (deadline && now > deadline) return false;
            if (idle && now - idled >= 50) {
                idled = now;
                if (!idle()) return false;
            }
            pump(2);
            if (done()) return true;
        }
    }
};

Session::Session(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Session::~Session() {
    if (impl_->host) {  // (the guests still get the last frames, then the end)
        impl_->host->end();
        impl_->wait([&] { return impl_->host->idle(); }, now_ms() + 2000, {});
    }
    if (impl_->client) {
        impl_->client->leave();
        impl_->pump(0);
    }
}

std::unique_ptr<Session> Session::host(std::uint16_t port, const std::string& game, const Start& start, int seconds,
                                       std::string& error, const Idle& idle, int guests) {
    auto impl = std::make_unique<Impl>();
    impl->socket = open_udp(port);
    if (impl->socket == kNoSocket) {
        error = "cannot listen on UDP port " + std::to_string(port);
        return nullptr;
    }
    impl->host = std::make_unique<Host>(game, start);
    Host& h = *impl->host;
    if (!impl->wait([&] { return h.guests() >= guests && h.all_ready(); }, now_ms() + std::uint64_t(seconds) * 1000, idle)) {
        error = h.guests() ? "not enough players joined" : "nobody joined";
        return nullptr;
    }
    if (guests) h.begin();
    return std::unique_ptr<Session>(new Session(std::move(impl)));
}

std::unique_ptr<Session> Session::join(const std::string& address, const std::string& game, int seconds, std::string& error,
                                       const Idle& idle, const Bytes& character) {
    auto impl = std::make_unique<Impl>();
    if (!resolve(address, impl->host_peer)) {
        error = "not an address:port: " + address;
        return nullptr;
    }
    impl->socket = open_udp(0);
    if (impl->socket == kNoSocket) {
        error = "cannot open a UDP socket";
        return nullptr;
    }
    impl->client = std::make_unique<Client>(game);
    Client& c = *impl->client;
    if (!impl->wait([&] { return c.start() != nullptr; }, now_ms() + std::uint64_t(seconds) * 1000, idle)) {
        error = c.error().empty() ? "the host does not answer" : c.error();
        return nullptr;
    }
    c.ready(character);
    impl->pump(0);
    return std::unique_ptr<Session>(new Session(std::move(impl)));
}

std::unique_ptr<Session> Session::host(const Carrier& carrier, const std::string& game, const Start& start, int seconds,
                                       std::string& error, const Idle& idle, int guests) {
    auto impl = std::make_unique<Impl>();
    impl->carrier = carrier;
    impl->host = std::make_unique<Host>(game, start);
    Host& h = *impl->host;
    h.name_seats();
    if (guests && !impl->wait([&] { return h.guests() >= guests && h.all_ready(); }, now_ms() + std::uint64_t(seconds) * 1000, idle)) {
        error = "not everyone arrived";
        return nullptr;
    }
    if (guests) h.begin();
    return std::unique_ptr<Session>(new Session(std::move(impl)));
}

std::unique_ptr<Session> Session::join(const Carrier& carrier, const std::string& game, int seconds, std::string& error,
                                       const Idle& idle, const Bytes& character) {
    auto impl = std::make_unique<Impl>();
    impl->carrier = carrier;
    impl->client = std::make_unique<Client>(game);
    Client& c = *impl->client;
    if (!impl->wait([&] { return c.start() != nullptr; }, now_ms() + std::uint64_t(seconds) * 1000, idle)) {
        error = c.error().empty() ? "the others do not answer" : c.error();
        return nullptr;
    }
    c.ready(character);
    impl->pump(0);
    return std::unique_ptr<Session>(new Session(std::move(impl)));
}

std::unique_ptr<Session> Session::joining(const Carrier& carrier, const std::string& game, const Bytes& character) {
    auto impl = std::make_unique<Impl>();
    impl->carrier = carrier;
    impl->character = character;
    impl->client = std::make_unique<Client>(game);
    return std::unique_ptr<Session>(new Session(std::move(impl)));
}

bool Session::joined() {
    if (!impl_->client) return true;
    impl_->pump(0);
    Client& c = *impl_->client;
    if (!c.error().empty()) impl_->error = c.error();
    if (!impl_->ready_sent && c.error().empty() && c.start()) {
        c.ready(impl_->character);
        impl_->ready_sent = true;
        impl_->pump(0);
    }
    return impl_->ready_sent;
}

bool Session::hosting() const { return impl_->host != nullptr; }

const Start& Session::start() const {
    const Start* s = impl_->client ? impl_->client->start() : nullptr;
    return s ? *s : impl_->no_start;
}

Bytes Session::character(int slot) const { return impl_->host ? impl_->host->character(slot) : Bytes{}; }

int Session::slot() const { return impl_->client ? impl_->client->slot() : 0; }

bool Session::guest_pad(int slot, Pad& pad, const Idle& idle) {
    Host& h = *impl_->host;
    impl_->pump(0);
    if (!h.can_advance() && !impl_->wait([&] { return h.can_advance(); }, 0, idle)) return false;
    return h.pad(slot, pad);
}

void Session::send(const Frame& frame) {
    impl_->host->send(frame);
    impl_->pump(0);
}

bool Session::next_frame(const Pad& pad, Frame& frame, const Idle& idle) {
    Client& c = *impl_->client;
    c.input(pad);
    impl_->pump(0);
    if (c.take(frame)) return true;
    bool got = false;
    if (!impl_->wait([&] { return got || (got = c.take(frame)); }, 0, idle)) {
        impl_->error = c.error();
        return false;
    }
    return true;
}

void Session::done(std::uint64_t number, std::uint64_t hash) {
    if (impl_->host) {
        if (number % kHashEvery == 0) impl_->host->hash(number, hash);
    } else {
        if (number % kHashEvery == 0) impl_->client->hash(number, hash);
        impl_->client->played(number);
    }
    impl_->pump(0);
}

void Session::mail(int to, const Bytes& data) {
    if (impl_->host)
        impl_->host->mail(to, data);
    else
        impl_->client->mail(to, data);
    impl_->pump(0);
}

bool Session::poll(Mail& out) {
    impl_->pump(0);
    if (impl_->client && !impl_->client->error().empty()) impl_->error = impl_->client->error();
    return impl_->host ? impl_->host->take_mail(out) : impl_->client->take_mail(out);
}

unsigned Session::present() const { return impl_->host ? impl_->host->present() : impl_->client->present(); }

std::uint64_t Session::desync() const { return impl_->host ? impl_->host->desync() : impl_->client->desync(); }

const std::string& Session::error() const { return impl_->error; }
End Session::end() const { return impl_->client ? impl_->client->end() : End::None; }

}  // namespace netplay
