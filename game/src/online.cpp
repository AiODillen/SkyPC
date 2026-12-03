#include "online.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <random>
#include <sstream>
#include <thread>

#include "http.hpp"
#include "online_sync.hpp"

namespace online {
namespace {

using Clock = std::chrono::steady_clock;
constexpr std::chrono::seconds kFirstWait{30}, kLongestWait{900};
constexpr const char* kAccountHeader = "skypc-account 1";
constexpr const char* kUserAgent = "skypc";

// <data dir>/online-account.txt: for each server, the secret made for it and the account it gave ("-": not yet).
struct Account {
    std::string secret, id;
};
using Accounts = std::map<std::string, Account>;

std::filesystem::path account_file(const Config& c) { return c.data_dir / "online-account.txt"; }

Accounts read_accounts(const std::filesystem::path& file) {
    Accounts out;
    std::ifstream in(file);
    std::string line;
    if (!std::getline(in, line) || line != kAccountHeader) return out;
    while (std::getline(in, line)) {
        std::istringstream l(line);
        std::string server;
        Account a;
        if (l >> server >> a.secret >> a.id) out[server] = a.id == "-" ? Account{a.secret, ""} : a;
    }
    return out;
}

// Readable by us only: it is made empty, closed to others, filled and then moved into place.
bool write_accounts(const std::filesystem::path& file, const Accounts& all) {
    std::error_code ec;
    if (all.empty()) {
        std::filesystem::remove(file, ec);
        return !ec;
    }
    std::filesystem::create_directories(file.parent_path(), ec);
    std::filesystem::path temporary = file;
    temporary += ".tmp";
    std::filesystem::remove(temporary, ec);
    std::ofstream(temporary).close();
    std::filesystem::permissions(temporary, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write, ec);
    {
        std::ofstream out(temporary, std::ios::trunc);
        out << kAccountHeader << '\n';
        for (const auto& [server, a] : all) out << server << ' ' << a.secret << ' ' << (a.id.empty() ? "-" : a.id) << '\n';
        out.close();
        if (!out) return false;
    }
    std::filesystem::rename(temporary, file, ec);
    return !ec;
}

std::string new_secret() {
    std::random_device random;
    std::string out;
    for (int i = 0; i < 8; ++i) {
        char word[9];
        std::snprintf(word, sizeof word, "%08x", static_cast<unsigned>(random()));
        out += word;
    }
    return out;
}

// The team's name as the server takes it: 1-20 printable characters (game bytes read as Latin-1).
std::string display_name(const std::string& bytes) {
    std::string out;
    for (const char ch : bytes.substr(0, 20)) {
        const unsigned char c = static_cast<unsigned char>(ch);
        out += (c >= 0x20 && c <= 0x7e) || (c >= 0xa1 && c != 0xad) ? ch : '?';
    }
    return out.empty() ? "Team" : out;
}

// "account": "<32 hex>"
std::string account_in(const std::string& body) {
    size_t at = body.find("\"account\"");
    if (at == std::string::npos) return {};
    at = body.find('"', body.find(':', at + 9));
    if (at == std::string::npos || body.size() < at + 34 || body[at + 33] != '"') return {};
    const std::string id = body.substr(at + 1, 32);
    return id.find_first_not_of("0123456789abcdef") == std::string::npos ? id : std::string();
}

class Client {
public:
    ~Client() { stop(); }

    void configure(const Config& c) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (c == config_) return;
        const bool moved = c.server != config_.server || c.enabled != config_.enabled || c.save_path != config_.save_path;
        if (moved) {
            retry_at_ = {};
            wait_ = kFirstWait;
            dirty_ = true;
            if (c.save_path != config_.save_path) state_.reset();
            if (config_.enabled && !c.enabled && uploading_) cancel_ = true;  // (just switched off)
        }
        config_ = c;
        if (moved) {
            if (!c.enabled) status_ = "Off";
            else if (!http::allowed(c.server)) status_ = "Enter a server address (https)";
            else status_ = "Waiting for the next save";
        }
        wake();
    }

    void committed(ledger::State state) {
        std::lock_guard<std::mutex> lock(mutex_);
        state_ = std::move(state);
        dirty_ = true;
        wake();
    }

    std::string status() {
        std::lock_guard<std::mutex> lock(mutex_);
        return status_;
    }

    void delete_data() {
        std::lock_guard<std::mutex> lock(mutex_);
        delete_ = true;
        // Off from here on: nothing is sent after the deletion, whenever the settings' change arrives; and that change
        // must not read as a new switching off, which would stop the deletion itself.
        config_.enabled = false;
        if (uploading_) cancel_ = true;
        status_ = "Deleting your online data...";
        wake();
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
            cancel_ = true;
            changed_.notify_all();
        }
        if (thread_.joinable()) thread_.join();
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = false;
    }

private:
    // (mutex_ held)
    bool ready() const {
        return delete_ || (dirty_ && state_ && config_.enabled && !config_.save_path.empty() && http::allowed(config_.server));
    }
    void wake() {
        if (!thread_.joinable() && ready()) thread_ = std::thread([this] { run(); });
        changed_.notify_all();
    }

    void run() {
        std::unique_lock<std::mutex> lock(mutex_);
        while (!stopping_) {
            if (!ready()) {
                changed_.wait(lock);
                continue;
            }
            if (!delete_ && Clock::now() < retry_at_) {
                changed_.wait_until(lock, retry_at_);
                continue;
            }
            const Config config = config_;
            cancel_ = false;
            if (delete_) {
                delete_ = false;
                lock.unlock();
                const std::string result = remove(config);
                lock.lock();
                status_ = result;
                continue;
            }
            const ledger::State state = *state_;
            dirty_ = false;
            uploading_ = true;
            lock.unlock();
            const std::optional<std::string> problem = upload(config, state);
            lock.lock();
            uploading_ = false;
            if (stopping_) break;
            if (cancel_) continue;  // (switched off meanwhile)
            if (problem) {
                std::fprintf(stderr, "online: %s\n", problem->c_str());
                status_ = "Not sent: " + *problem;
                dirty_ = true;
                retry_at_ = Clock::now() + wait_;
                wait_ = std::min(wait_ * 2, kLongestWait);
            } else {
                status_ = "Up to date";
                retry_at_ = {};
                wait_ = kFirstWait;
            }
        }
    }

    std::optional<http::Response> request(const Config& c, const std::string& method, const std::string& path,
                                          const std::string& bearer, std::string body) {
        std::string base = c.server;
        while (!base.empty() && base.back() == '/') base.pop_back();
        http::Request r;
        r.method = method, r.url = base + path, r.agent = kUserAgent, r.bearer = bearer, r.body = std::move(body);
        r.scratch = c.data_dir;
        return http::send(r, &cancel_);
    }

    static std::string refusal(const std::optional<http::Response>& r) {
        return r ? "server refused (status " + std::to_string(r->status) + ")" : "server not reachable";
    }

    // The account on c's server, made if need be. No value: done, `account` is set.
    std::optional<std::string> join(const Config& c, Account& account) {
        Accounts all = read_accounts(account_file(c));
        Account& a = all[c.server];
        if (a.secret.size() != 64) a = {new_secret(), ""};
        // (the secret is on disk before the server hears it: a lost answer does not leave a second account behind)
        if (!write_accounts(account_file(c), all)) return "cannot write the account file";
        if (a.id.empty()) {
            const auto r = request(c, "POST", "/v1/join", "",
                                   "{\"secret\":" + json_string(a.secret) + ",\"name\":" + json_string(display_name(c.team_name)) + "}");
            if (!r || r->status != 200) return refusal(r);
            a.id = account_in(r->body);
            if (a.id.empty()) return "server answered nonsense";
            if (!write_accounts(account_file(c), all)) return "cannot write the account file";
        }
        account = a;
        return std::nullopt;
    }

    // Sends everything the server does not have. No value: nothing is left.
    std::optional<std::string> upload(const Config& c, const ledger::State& state) {
        Account account;
        if (auto problem = join(c, account)) return problem;
        std::filesystem::path file = c.save_path;
        file += ".online";
        Acked acked;
        load(file, acked);  // (damaged: send again; the server takes repeats)
        for_account(acked, account.id);
        size_t sent = 0;
        bool rejoined = false;
        while (const auto batch = next_batch(state, acked)) {
            const auto r = request(c, "POST", "/v1/records", account.secret, batch->json);
            if (r && r->status == 401 && !rejoined) {  // (the server has forgotten us)
                rejoined = true;
                Accounts all = read_accounts(account_file(c));
                all[c.server].id.clear();
                write_accounts(account_file(c), all);
                if (auto problem = join(c, account)) return problem;
                acked = {};
                for_account(acked, account.id);
                continue;
            }
            if (!r || r->status != 200) return refusal(r);
            if (!apply_answer(r->body, *batch, acked)) return "server answered nonsense";
            if (!save(file, acked)) return "cannot write " + file.filename().string();
            sent += batch->items.size();
        }
        if (sent) std::fprintf(stderr, "online: sent %zu, 0 left\n", sent);
        return std::nullopt;
    }

    std::string remove(const Config& c) {
        if (!http::allowed(c.server)) return "Enter a server address (https)";
        Accounts all = read_accounts(account_file(c));
        const auto it = all.find(c.server);
        if (it == all.end()) return "There is no online data for this server";
        {
            const auto r = request(c, "DELETE", "/v1/account", it->second.secret, "");
            // (401: the server has no such account: there is nothing left to delete)
            if (!r || (r->status != 200 && r->status != 401)) {
                std::fprintf(stderr, "online: not deleted, %s\n", refusal(r).c_str());
                return "Not deleted: " + refusal(r);
            }
            all.erase(it);
            write_accounts(account_file(c), all);
        }
        std::error_code ec;
        std::filesystem::path file = c.save_path;
        file += ".online";
        if (!c.save_path.empty()) std::filesystem::remove(file, ec);
        std::fprintf(stderr, "online: data deleted\n");
        return "Your online data was deleted";
    }

    std::mutex mutex_;
    std::condition_variable changed_;
    std::thread thread_;
    std::atomic<bool> cancel_{false};
    bool stopping_ = false, dirty_ = false, delete_ = false, uploading_ = false;
    Config config_;
    std::optional<ledger::State> state_;
    Clock::time_point retry_at_{};
    std::chrono::seconds wait_ = kFirstWait;
    std::string status_ = "Off";
};

Client& client() {
    static Client c;
    return c;
}

}  // namespace

void configure(const Config& c) { client().configure(c); }
void committed(ledger::State state) { client().committed(std::move(state)); }
std::string status() { return client().status(); }
void delete_data() { client().delete_data(); }
void shutdown() { client().stop(); }

}  // namespace online
