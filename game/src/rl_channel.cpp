// RecompLauncher's achievement channel, the game's side (rl_channel.hpp).
#include "rl_channel.hpp"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace rl {
namespace {

#ifdef _WIN32
using Handle = HANDLE;
const Handle kNone = INVALID_HANDLE_VALUE;
#else
using Handle = int;
constexpr Handle kNone = -1;
#endif

std::mutex g_mutex;
Handle g_conn = kNone;
bool g_quiet = false;
std::string g_inbuf, g_presence;
std::chrono::steady_clock::time_point g_presence_at{};

void close_locked() {
    if (g_conn == kNone) return;
#ifdef _WIN32
    CloseHandle(g_conn);
#else
    ::close(g_conn);
#endif
    g_conn = kNone;
}

Handle open_session(const std::string& name) {
#ifdef _WIN32
    const std::string path = name.rfind("\\\\.\\pipe\\", 0) == 0 ? name : "\\\\.\\pipe\\" + name;
    HANDLE h = INVALID_HANDLE_VALUE;
    for (int tries = 0; tries < 4; ++tries) {  // (the launcher keeps a spare instance; it can be busy while it swaps)
        h = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE || GetLastError() != ERROR_PIPE_BUSY) break;
        if (!WaitNamedPipeA(path.c_str(), 1000)) break;
    }
    if (h != INVALID_HANDLE_VALUE) {
        DWORD mode = PIPE_READMODE_BYTE;
        SetNamedPipeHandleState(h, &mode, nullptr, nullptr);
    }
    return h;
#else
    sockaddr_un sa{};
    if (name.size() >= sizeof sa.sun_path) return kNone;
    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return kNone;
    sa.sun_family = AF_UNIX;
    std::memcpy(sa.sun_path, name.c_str(), name.size() + 1);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&sa), sizeof sa) != 0) {
        ::close(fd);
        return kNone;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    return fd;
#endif
}

// One line; a broken connection is closed quietly (the game goes on, achievements stop reporting).
void send_locked(const std::string& json) {
    if (g_conn == kNone) return;
    const std::string line = json + "\n";
#ifdef _WIN32
    DWORD written = 0;
    if (!WriteFile(g_conn, line.data(), DWORD(line.size()), &written, nullptr) || written != line.size()) close_locked();
#else
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
    size_t off = 0;
    int spins = 0;
    while (off < line.size()) {
        const ssize_t w = send(g_conn, line.data() + off, line.size() - off, MSG_NOSIGNAL);
        if (w > 0) { off += size_t(w); continue; }
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) && ++spins < 100000) continue;
        close_locked();
        return;
    }
#endif
}

void send(const std::string& json) {
    std::lock_guard lock(g_mutex);
    send_locked(json);
}

// Reads what has arrived without waiting: >0 bytes, 0 none, -1 closed.
int read_some(char* buf, int cap) {
#ifdef _WIN32
    DWORD avail = 0, got = 0;
    if (!PeekNamedPipe(g_conn, nullptr, 0, nullptr, &avail, nullptr)) return -1;
    if (avail == 0) return 0;
    if (!ReadFile(g_conn, buf, avail < DWORD(cap) ? avail : DWORD(cap), &got, nullptr)) return -1;
    return int(got);
#else
    const ssize_t r = recv(g_conn, buf, size_t(cap), 0);
    if (r > 0) return int(r);
    if (r == 0) return -1;
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? 0 : -1;
#endif
}

// The value of "t" in a line (the launcher's messages are flat objects).
std::string type_of(const std::string& line) {
    const size_t k = line.find("\"t\"");
    if (k == std::string::npos) return "";
    const size_t q1 = line.find('"', line.find(':', k) + 1);
    const size_t q2 = q1 == std::string::npos ? q1 : line.find('"', q1 + 1);
    return q2 == std::string::npos ? "" : line.substr(q1 + 1, q2 - q1 - 1);
}

}  // namespace

std::string json_escape(const std::string& s) {
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') out += '\\', out += c;
        else if (c == '\n') out += "\\n";
        else if (uint8_t(c) >= 0x20) out += c;
    }
    return out + "\"";
}

bool connect_to(const std::string& session, const std::string& game, const std::string& version) {
    std::lock_guard lock(g_mutex);
    close_locked();
    g_quiet = false, g_inbuf.clear(), g_presence.clear();
    if (session.empty()) return false;
    g_conn = open_session(session);
    if (g_conn == kNone) return false;
    std::string hello = "{\"t\":\"hello\",\"sdk\":1,\"console\":\"nds\",\"memory\":false";
    if (!game.empty()) hello += ",\"game\":" + json_escape(game);
    if (!version.empty()) hello += ",\"version\":" + json_escape(version);
    send_locked(hello + "}");
    return g_conn != kNone;
}

bool connect(const std::string& game, const std::string& version) {
    const char* session = std::getenv("RL_SESSION");
    return session && *session && connect_to(session, game, version);
}

bool connected() {
    std::lock_guard lock(g_mutex);
    return g_conn != kNone;
}

void close() {
    std::lock_guard lock(g_mutex);
    close_locked();
}

void poll() {
    std::lock_guard lock(g_mutex);
    if (g_conn == kNone) return;
    char buf[4096];
    for (int i = 0; i < 16; ++i) {
        const int n = read_some(buf, sizeof buf);
        if (n < 0) { close_locked(); return; }
        if (n == 0) break;
        g_inbuf.append(buf, size_t(n));
        if (g_inbuf.size() > (1u << 20)) g_inbuf.clear();  // (a runaway line: drop it)
    }
    for (size_t nl; (nl = g_inbuf.find('\n')) != std::string::npos;) {
        const std::string line = g_inbuf.substr(0, nl);
        g_inbuf.erase(0, nl + 1);
        if (type_of(line) == "quiet") g_quiet = true;
        // ("list" carries memory rules and "peek" asks for memory: neither applies to an events-only game)
    }
}

bool quiet() {
    std::lock_guard lock(g_mutex);
    return g_quiet && g_conn != kNone;
}

void event(const std::string& name, uint64_t frame) {
    send("{\"t\":\"event\",\"name\":" + json_escape(name) + ",\"frame\":" + std::to_string(frame) + "}");
}

void save_loaded(uint64_t frame) { send("{\"t\":\"save_loaded\",\"frame\":" + std::to_string(frame) + "}"); }

void casual(const std::string& reason) { send("{\"t\":\"casual\",\"reason\":" + json_escape(reason) + "}"); }

void presence(const std::string& text) {
    std::lock_guard lock(g_mutex);
    const auto now = std::chrono::steady_clock::now();
    if (g_conn == kNone || text == g_presence || now - g_presence_at < std::chrono::seconds(5)) return;
    g_presence = text, g_presence_at = now;
    send_locked("{\"t\":\"presence\",\"text\":" + json_escape(text) + "}");
}

}  // namespace rl
