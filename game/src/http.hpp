#pragma once
// One HTTP request, waited for on the calling thread (never the game's): the system's curl on Linux and macOS, WinHTTP on
// Windows. There is no HTTP library in the program.
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace http {

struct Response {
    int status = 0;
    std::string body;
    // Two response headers the online protocol needs (the final response only, never a redirect's or a 100's). Absent when the
    // header is missing or is not a plain decimal number (Retry-After may also be an HTTP date: that counts as absent).
    std::optional<std::int64_t> server_time_ms;  // X-Server-Time, milliseconds
    std::optional<std::int64_t> retry_after_s;   // Retry-After, seconds
};
struct Request {
    std::string method, url, agent;
    std::string bearer;                // a secret: never on a command line
    std::string body;                  // sent as application/json
    std::filesystem::path scratch;     // a private folder, needed to hand curl a bearer or a body
    size_t max_body = 1u << 20;        // a longer answer counts as none
    std::vector<std::string> headers;  // more "Name: value" lines (nothing secret)
    bool follow_redirects = false;     // never with a bearer
    int timeout_s = 30;                // the whole request (curl --max-time; WinHTTP receive timeout and body deadline), 1..3600
};

// No value: no answer (not allowed, unreachable, too long, too slow, cancelled). Any status is an answer.
std::optional<Response> send(const Request& r, const std::atomic<bool>* cancel = nullptr);
// https to anywhere, http only to this machine; no user names in the address.
bool allowed(const std::string& url);

// Pieces of the backends that are plain string work, exposed so that tests can check them without a network.
namespace detail {
// Digits only, at most 18 of them (so it fits int64); anything else (sign, blank, date, junk) is nullopt. Surrounding blanks are
// ignored.
std::optional<std::int64_t> parse_decimal(std::string_view s);
// Reads X-Server-Time and Retry-After (names compared without regard to case) from a block of header lines ("Name: value" lines
// separated by CRLF or LF; a status line is ignored) into `out`.
void read_headers(std::string_view block, Response& out);
// The 1..3600 s the backends use for r.timeout_s.
int clamp_timeout_s(int s);
// The arguments of the curl command for `r`. `bearer_at` and `body_at` are curl "@file" arguments (empty: none). The headers of
// the answer go to stdout in front of the body (-D -), the status code after it.
std::vector<std::string> curl_args(const Request& r, const std::string& bearer_at, const std::string& body_at);
// Splits curl's output (header blocks, body, "\n", status code) into a Response. nullopt: no status, a body longer than
// r.max_body, or output that does not start with a header block.
std::optional<Response> parse_curl_output(const std::string& output, const Request& r);
}  // namespace detail

}  // namespace http
