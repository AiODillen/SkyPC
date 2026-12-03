#include "update_check.hpp"

#include <atomic>
#include <cstdio>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "http.hpp"
#include "release_info.hpp"
#include "report.hpp"

namespace update {

namespace {

constexpr const char* kReleasesUrl = "";  // (SkyPC has no repository yet: no update check)
constexpr size_t kMaxBody = 1024 * 1024;  // a release list is far smaller; anything bigger is not what we asked for

std::string user_agent(const std::string& current) { return "skypc/" + current.substr(0, current.find(' ')); }

// GET `url`, following redirects. True with the body on a 200 answer.
bool http_get(const std::string& url, const std::string& agent, std::string& body) {
    http::Request request;
    request.method = "GET", request.url = url, request.agent = agent, request.max_body = kMaxBody;
    request.headers = {"Accept: application/vnd.github+json"};
    request.follow_redirects = true;
    auto response = http::send(request);
    if (!response || response->status != 200) return false;
    body = std::move(response->body);
    return true;
}

std::mutex g_mutex;
std::atomic<bool> g_started{false};
bool g_found = false;
Available g_available;

void check(std::string current) {
    std::string body;
    if (!http_get(kReleasesUrl, user_agent(current), body)) {
        std::printf("update check: no answer from GitHub\n");
        return;
    }
    std::vector<Release> releases;
    if (!parse_releases(body, releases)) {
        std::printf("update check: the answer was not a list of releases\n");
        return;
    }
    // The newest of the releases that is newer than this build (the list is newest first).
    for (const Release& r : releases) {
        if (!is_newer(r.tag, current)) continue;
        std::lock_guard<std::mutex> lock(g_mutex);
        g_available = {display_version(r.tag), r.url.empty() ? std::string(report::kRepositoryUrl) + "/releases" : r.url,
                       plain_notes(r.notes)};
        g_found = true;
        std::printf("update check: %s is available\n", g_available.version.c_str());
        return;
    }
    std::printf("update check: up to date\n");
}

}  // namespace

void start(const std::string& current) {
    if (g_started.exchange(true) || !*kReleasesUrl) return;
    // Detached: the program may end while the request waits (the answer is of no use then).
    std::thread(check, current).detach();
}

bool available(Available& out) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_found) return false;
    out = g_available;
    return true;
}

}  // namespace update
