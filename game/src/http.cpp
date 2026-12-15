#include "http.hpp"

#include <algorithm>
#include <cstdlib>
#include <string_view>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#else
#include <fcntl.h>
#include <unistd.h>

#include "process.hpp"
#endif

namespace http {
namespace {

constexpr size_t kMaxHeaderBytes = 16384;  // what curl may print in front of the body (all header blocks together)

bool one_line(const std::string& s) { return s.find_first_of("\r\n") == std::string::npos; }

bool digits(const std::string& s) {
    return !s.empty() && s.size() <= 5 && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

bool iequals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++) {
        const char x = a[i] >= 'A' && a[i] <= 'Z' ? char(a[i] - 'A' + 'a') : a[i];
        const char y = b[i] >= 'A' && b[i] <= 'Z' ? char(b[i] - 'A' + 'a') : b[i];
        if (x != y) return false;
    }
    return true;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

bool sendable(const Request& r) {
    if (!allowed(r.url) || !one_line(r.method) || !one_line(r.agent) || !one_line(r.bearer)) return false;
    if (r.follow_redirects && !r.bearer.empty()) return false;
    return std::all_of(r.headers.begin(), r.headers.end(), one_line);
}

#ifdef _WIN32

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

struct Handle {
    HINTERNET h = nullptr;
    ~Handle() {
        if (h) WinHttpCloseHandle(h);
    }
};

// WinHTTP with the system's proxy settings and certificates.
std::optional<Response> perform(const Request& r) {
    const std::wstring url = widen(r.url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof parts;
    wchar_t host[256] = {}, path[2048] = {};
    parts.lpszHostName = host;
    parts.dwHostNameLength = DWORD(std::size(host));
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = DWORD(std::size(path));
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) return std::nullopt;

    Handle session, connection, request;
    const bool secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
    session.h = WinHttpOpen(widen(r.agent).c_str(), secure ? WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY : WINHTTP_ACCESS_TYPE_NO_PROXY,
                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.h) return std::nullopt;
    // Resolve and connect keep their short limits; sending and receiving (a long poll waits for its first byte) get the request's.
    const int budget_ms = detail::clamp_timeout_s(r.timeout_s) * 1000;
    WinHttpSetTimeouts(session.h, 10000, 10000, std::max(20000, budget_ms), budget_ms);
    connection.h = WinHttpConnect(session.h, host, parts.nPort, 0);
    if (!connection.h) return std::nullopt;
    request.h = WinHttpOpenRequest(connection.h, widen(r.method).c_str(), path, nullptr, WINHTTP_NO_REFERER,
                                   WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request.h) return std::nullopt;
    if (!r.follow_redirects) {
        DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if (!WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof never)) return std::nullopt;
    }
    std::string headers;
    for (const std::string& h : r.headers) headers += h + "\r\n";
    if (!r.bearer.empty()) headers += "Authorization: Bearer " + r.bearer + "\r\n";
    if (!r.body.empty()) headers += "Content-Type: application/json\r\n";
    const std::wstring wheaders = widen(headers);
    if (!WinHttpSendRequest(request.h, wheaders.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : wheaders.c_str(), DWORD(wheaders.size()),
                            r.body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(r.body.data()), DWORD(r.body.size()),
                            DWORD(r.body.size()), 0) ||
        !WinHttpReceiveResponse(request.h, nullptr))
        return std::nullopt;
    DWORD status = 0, size = sizeof status;
    if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status,
                             &size, WINHTTP_NO_HEADER_INDEX))
        return std::nullopt;
    Response out;
    out.status = int(status);
    // The two headers the protocol reads (custom headers; absent when WinHTTP does not have them).
    for (const auto& [name, target] : {std::pair<const wchar_t*, std::optional<std::int64_t>*>{L"X-Server-Time", &out.server_time_ms},
                                       std::pair<const wchar_t*, std::optional<std::int64_t>*>{L"Retry-After", &out.retry_after_s}}) {
        wchar_t value[64] = {};
        DWORD bytes = sizeof value - sizeof(wchar_t);
        if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_CUSTOM, name, value, &bytes, WINHTTP_NO_HEADER_INDEX)) continue;
        std::string narrow;
        for (DWORD i = 0; i < bytes / sizeof(wchar_t); i++) narrow += value[i] < 0x80 ? char(value[i]) : '?';
        *target = detail::parse_decimal(narrow);
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(detail::clamp_timeout_s(r.timeout_s));
    for (;;) {
        DWORD available = 0;
        if (std::chrono::steady_clock::now() > deadline || !WinHttpQueryDataAvailable(request.h, &available)) return std::nullopt;
        if (available == 0) return out;
        const size_t at = out.body.size();
        if (at + available > r.max_body) return std::nullopt;
        out.body.resize(at + available);
        DWORD read = 0;
        if (!WinHttpReadData(request.h, out.body.data() + at, available, &read)) return std::nullopt;
        out.body.resize(at + read);
    }
}

#else

// A file only we can read, gone again when the request is over.
class Secret {
public:
    Secret(const std::filesystem::path& folder, const std::string& text) {
        if (folder.empty()) return;
        std::string name = (folder / ".http-XXXXXX").string();
        const int fd = mkstemp(name.data());  // (created 0600)
        if (fd < 0) return;
        path_ = name;
        ok_ = write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size());
        ok_ = close(fd) == 0 && ok_;
    }
    ~Secret() {
        if (!path_.empty()) unlink(path_.c_str());
    }
    Secret(const Secret&) = delete;
    Secret& operator=(const Secret&) = delete;
    bool ok() const { return ok_; }
    std::string at() const { return "@" + path_; }

private:
    std::string path_;
    bool ok_ = false;
};

// The system's curl, found where distributions put it.
std::optional<Response> perform(const Request& r, const std::atomic<bool>* cancel) {
    std::string curl;
    for (const char* c : {"/usr/bin/curl", "/bin/curl", "/usr/local/bin/curl"})
        if (std::filesystem::exists(c)) {
            curl = c;
            break;
        }
    if (curl.empty()) return std::nullopt;
    std::optional<Secret> headers, body;
    std::string bearer_at, body_at;
    if (!r.bearer.empty()) {
        headers.emplace(r.scratch, "Authorization: Bearer " + r.bearer + "\n");
        if (!headers->ok()) return std::nullopt;
        bearer_at = headers->at();
    }
    if (!r.body.empty()) {
        body.emplace(r.scratch, r.body);
        if (!body->ok()) return std::nullopt;
        body_at = body->at();
    }
    const std::vector<std::string> args = detail::curl_args(r, bearer_at, body_at);
    // (the headers of the answer come in front of the body: leave room for them)
    const proc::Result result = proc::run(curl, args, cancel, r.max_body + kMaxHeaderBytes + 16);
    if (!result.started || result.exit_code != 0) return std::nullopt;
    return detail::parse_curl_output(result.output, r);
}

#endif

}  // namespace

namespace detail {

std::optional<std::int64_t> parse_decimal(std::string_view s) {
    s = trim(s);
    if (s.empty() || s.size() > 18) return std::nullopt;
    std::int64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return std::nullopt;
        v = v * 10 + (c - '0');
    }
    return v;
}

void read_headers(std::string_view block, Response& out) {
    size_t at = 0;
    while (at < block.size()) {
        size_t end = block.find('\n', at);
        if (end == std::string_view::npos) end = block.size();
        const std::string_view line = block.substr(at, end - at);
        at = end + 1;
        const size_t colon = line.find(':');
        if (colon == std::string_view::npos) continue;  // (also the status line)
        const std::string_view name = trim(line.substr(0, colon));
        if (iequals(name, "X-Server-Time")) out.server_time_ms = parse_decimal(line.substr(colon + 1));
        else if (iequals(name, "Retry-After")) out.retry_after_s = parse_decimal(line.substr(colon + 1));
    }
}

int clamp_timeout_s(int s) { return std::clamp(s, 1, 3600); }

std::vector<std::string> curl_args(const Request& r, const std::string& bearer_at, const std::string& body_at) {
    // (-q first: the user's .curlrc must not add redirects, proxies or output to this)
    std::vector<std::string> args{"-q", "-s", "--globoff", "--proto", "=http,https", "--connect-timeout", "10", "--max-time",
                                  std::to_string(clamp_timeout_s(r.timeout_s)), "--max-filesize", std::to_string(r.max_body), "-X", r.method,
                                  "-A", r.agent, "-D", "-", "-w", "\n%{http_code}"};
    if (r.follow_redirects) args.insert(args.end(), {"-L", "--proto-redir", r.url.rfind("https://", 0) == 0 ? "=https" : "=http,https"});
    if (r.url.rfind("http://", 0) == 0) args.insert(args.end(), {"--noproxy", "*"});  // (this machine)
    for (const std::string& h : r.headers) args.insert(args.end(), {"-H", h});
    if (!bearer_at.empty()) args.insert(args.end(), {"-H", bearer_at});
    if (!body_at.empty()) args.insert(args.end(), {"-H", "Content-Type: application/json", "-H", "Expect:", "--data-binary", body_at});
    args.insert(args.end(), {"--url", r.url});
    return args;
}

std::optional<Response> parse_curl_output(const std::string& output, const Request& r) {
    const std::string_view all = output;
    size_t pos = 0;
    std::string_view last_block;
    // The header blocks: one per response curl saw (100 Continue, a proxy's CONNECT answer, redirects it followed), then the final one.
    while (all.compare(pos, 5, "HTTP/") == 0) {
        size_t end = pos;
        for (;;) {  // up to the blank line
            const size_t nl = all.find('\n', end);
            if (nl == std::string_view::npos) return std::nullopt;
            const std::string_view line = all.substr(end, nl - end);
            end = nl + 1;
            if (trim(line).empty()) break;
        }
        last_block = all.substr(pos, end - pos);
        pos = end;
        if (pos > kMaxHeaderBytes) return std::nullopt;
        const size_t eol = last_block.find('\n');
        const std::string_view status_line = last_block.substr(0, eol);
        const size_t sp = status_line.find(' ');
        const int code = sp == std::string_view::npos ? 0 : std::atoi(std::string(status_line.substr(sp + 1, 3)).c_str());
        const bool interim = (code >= 100 && code < 200) || (code == 200 && status_line.find("Connection established") != std::string_view::npos) ||
                             (r.follow_redirects && code >= 300 && code < 400);
        if (!interim) break;
    }
    if (last_block.empty()) return std::nullopt;
    const size_t at = output.rfind('\n');
    if (at == std::string::npos || at < pos) return std::nullopt;
    const size_t body_size = at - pos;
    if (body_size > r.max_body) return std::nullopt;
    Response out;
    out.status = std::atoi(output.c_str() + at + 1);
    if (!out.status) return std::nullopt;
    out.body = output.substr(pos, body_size);
    read_headers(last_block, out);
    return out;
}

}  // namespace detail

bool allowed(const std::string& url) {
    if (std::any_of(url.begin(), url.end(), [](char c) { return c <= 0x20 || c >= 0x7f; })) return false;
    const bool secure = url.rfind("https://", 0) == 0;
    if (!secure && url.rfind("http://", 0) != 0) return false;
    const size_t from = secure ? 8 : 7;
    const std::string authority = url.substr(from, url.find_first_of("/?#", from) - from);
    if (authority.empty() || authority.find_first_of("@\\") != std::string::npos) return false;
    size_t end;  // of the host
    if (authority[0] == '[') {
        end = authority.find(']');
        if (end == std::string::npos) return false;
        ++end;
    } else {
        end = std::min(authority.find(':'), authority.size());
    }
    const std::string host = authority.substr(0, end), rest = authority.substr(end);
    if (host.empty() || (!rest.empty() && (rest[0] != ':' || !digits(rest.substr(1))))) return false;
    return secure || host == "127.0.0.1" || host == "localhost" || host == "[::1]";
}

std::optional<Response> send(const Request& r, const std::atomic<bool>* cancel) {
    if (!sendable(r) || (cancel && cancel->load())) return std::nullopt;
#ifdef _WIN32
    // WinHTTP waits on its own thread, so that a cancel is answered at once; an abandoned request ends by its time limits.
    struct Shared {
        std::mutex mutex;
        std::condition_variable done;
        bool finished = false;
        std::optional<Response> response;
    };
    const auto shared = std::make_shared<Shared>();
    std::thread([shared, r] {
        auto response = perform(r);
        std::lock_guard<std::mutex> lock(shared->mutex);
        shared->response = std::move(response);
        shared->finished = true;
        shared->done.notify_all();
    }).detach();
    std::unique_lock<std::mutex> lock(shared->mutex);
    while (!shared->finished) {
        if (cancel && cancel->load()) return std::nullopt;
        shared->done.wait_for(lock, std::chrono::milliseconds(20));
    }
    return shared->response;
#else
    return perform(r, cancel);
#endif
}

}  // namespace http
