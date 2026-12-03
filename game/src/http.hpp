#pragma once
// One HTTP request, waited for on the calling thread (never the game's): the system's curl on Linux and macOS, WinHTTP on
// Windows. There is no HTTP library in the program.
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace http {

struct Response {
    int status = 0;
    std::string body;
};
struct Request {
    std::string method, url, agent;
    std::string bearer;                // a secret: never on a command line
    std::string body;                  // sent as application/json
    std::filesystem::path scratch;     // a private folder, needed to hand curl a bearer or a body
    size_t max_body = 1u << 20;        // a longer answer counts as none
    std::vector<std::string> headers;  // more "Name: value" lines (nothing secret)
    bool follow_redirects = false;     // never with a bearer
};

// No value: no answer (not allowed, unreachable, too long, too slow, cancelled). Any status is an answer.
std::optional<Response> send(const Request& r, const std::atomic<bool>* cancel = nullptr);
// https to anywhere, http only to this machine; no user names in the address.
bool allowed(const std::string& url);

}  // namespace http
