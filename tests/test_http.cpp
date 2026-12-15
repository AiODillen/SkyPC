// A command line for the HTTP helper (game/src/http.cpp), driven by test_http.py. The bearer secret comes from the
// environment (SECRET), so that it is not in this program's own arguments.
//   test_http_cli allowed URL
//   test_http_cli METHOD URL SCRATCH [--body TEXT] [--max N] [--cancel-after MS] [--follow] [--header LINE] [--timeout S]
//                 [--print-headers]   (after "status N": "server-time V|none" and "retry-after V|none" lines)
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include "http.hpp"

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "allowed") return std::puts(http::allowed(argv[2]) ? "yes" : "no") < 0;
    if (argc < 4) return 2;
    http::Request r;
    r.method = argv[1], r.url = argv[2], r.scratch = argv[3], r.agent = "skypc-test/1";
    if (const char* secret = std::getenv("SECRET")) r.bearer = secret;
    long cancel_after = -1;
    bool print_headers = false;
    for (int i = 4; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--follow") r.follow_redirects = true;
        else if (a == "--print-headers") print_headers = true;
        else if (i + 1 >= argc) return 2;
        else if (a == "--body") r.body = argv[++i];
        else if (a == "--max") r.max_body = std::strtoul(argv[++i], nullptr, 10);
        else if (a == "--header") r.headers.push_back(argv[++i]);
        else if (a == "--timeout") r.timeout_s = int(std::strtol(argv[++i], nullptr, 10));
        else if (a == "--cancel-after") cancel_after = std::strtol(argv[++i], nullptr, 10);
        else return 2;
    }
    std::atomic<bool> cancel{false}, done{false};
    std::thread timer([&] {
        for (long ms = 0; cancel_after >= 0 && !done; ms += 10) {
            if (ms >= cancel_after) {
                cancel = true;
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    });
    const auto response = http::send(r, &cancel);
    done = true;
    timer.join();
    if (!response) return std::puts("none") < 0;
    std::printf("status %d\n", response->status);
    if (print_headers) {
        const auto show = [](const char* name, const std::optional<std::int64_t>& v) {
            if (v) std::printf("%s %lld\n", name, static_cast<long long>(*v));
            else std::printf("%s none\n", name);
        };
        show("server-time", response->server_time_ms);
        show("retry-after", response->retry_after_s);
    }
    std::fwrite(response->body.data(), 1, response->body.size(), stdout);
    return 0;
}
