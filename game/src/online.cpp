#include "online.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <random>
#include <sstream>
#include <thread>
#include <utility>

#include "http.hpp"
#include "invasion_model.hpp"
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
    bool shared = false;  // a team of ours may be on that server (set before it is sent, cleared once taken back)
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
        if (!(l >> server >> a.secret >> a.id)) continue;
        if (a.id == "-") a.id.clear();
        std::string flag;
        a.shared = l >> flag && flag == "shared";
        out[server] = a;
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
        for (const auto& [server, a] : all)
            out << server << ' ' << a.secret << ' ' << (a.id.empty() ? "-" : a.id) << (a.shared ? " shared" : "") << '\n';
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
            forget_tasks();
        }
        const bool took_back = !moved && config_.share_team && !c.share_team && c.enabled;
        config_ = c;
        if (c.share_team) std::erase_if(tasks_, [](const Task& t) { return t.kind == Task::Unshare; });
        // Sharing is off: take back what was switched off just now, or what the account file says is still there (switched
        // off while the game was not running, or before the server could be told).
        else if (c.enabled && http::allowed(c.server) && (took_back || shared_on_server(c))) {
            std::erase_if(tasks_, [](const Task& t) { return t.kind == Task::Share || t.kind == Task::Unshare; });
            tasks_.push_back({Task::Unshare, "", "", false});
            task_retry_at_ = {};
        }
        if (moved) {
            if (!c.enabled) status_ = "Off";
            else if (!http::allowed(c.server)) status_ = "Enter a server address (https)";
            else status_ = "Waiting for the next save";
        }
        wake();
    }

    void entered_dungeon(std::string run, std::string team, bool ask_candidates, int ask_bounties) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!config_.enabled || !http::allowed(config_.server)) return;
        // (the last run's questions are of no use now)
        std::erase_if(tasks_, [](const Task& t) { return t.kind == Task::Share || t.kind == Task::Candidates || t.kind == Task::Bounties || t.kind == Task::News; });
        candidate_.reset();
        if (config_.share_team) tasks_.push_back({Task::Share, run, team, false});
        if (config_.invasions && ask_candidates) tasks_.push_back({Task::Candidates, run, team, false});
        if (config_.bounties && ask_bounties > 0) tasks_.push_back({Task::Bounties, run, team, false, ask_bounties});
        if (config_.share_team || config_.invasions || config_.bounties) tasks_.push_back({Task::News, run, "", false});
        task_retry_at_ = {};
        wake();
    }

    std::optional<Candidate> take_candidate() {
        std::lock_guard<std::mutex> lock(mutex_);
        return std::exchange(candidate_, std::nullopt);
    }

    std::vector<Candidate> take_bounties() {
        std::lock_guard<std::mutex> lock(mutex_);
        return std::exchange(bounties_, {});
    }

    void result(const std::string& token, bool won) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!config_.enabled || !http::allowed(config_.server)) return;
        tasks_.push_back({Task::Result, "", token, won});
        task_retry_at_ = {};
        wake();
    }

    std::vector<std::string> take_news() {
        std::lock_guard<std::mutex> lock(mutex_);
        return std::exchange(news_, {});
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
        forget_tasks();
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
    struct Task {
        enum Kind { Share, Unshare, Candidates, Bounties, News, Result } kind;
        std::string run, text;  // text: the team, or a result's token
        bool won = false;
        int count = 0;  // Bounties: how many
    };

    static bool shared_on_server(const Config& c) {
        const Accounts all = read_accounts(account_file(c));
        const auto it = all.find(c.server);
        return it != all.end() && it->second.shared;
    }
    static void set_shared(const Config& c, bool shared) {
        Accounts all = read_accounts(account_file(c));
        const auto it = all.find(c.server);
        if (it == all.end() || it->second.shared == shared) return;
        it->second.shared = shared;
        write_accounts(account_file(c), all);
    }

    // (mutex_ held)
    bool upload_ready() const {
        return dirty_ && state_ && config_.enabled && !config_.save_path.empty() && http::allowed(config_.server);
    }
    bool tasks_ready() const { return !tasks_.empty() && config_.enabled && http::allowed(config_.server); }
    bool ready() const { return delete_ || upload_ready() || tasks_ready(); }
    void forget_tasks() {
        tasks_.clear();
        candidate_.reset();
        bounties_.clear();
        news_.clear();
        task_retry_at_ = {};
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
            const bool task_due = tasks_ready() && Clock::now() >= task_retry_at_;
            if (!delete_ && !task_due && !(upload_ready() && Clock::now() >= retry_at_)) {
                Clock::time_point next = Clock::time_point::max();
                if (upload_ready()) next = retry_at_;
                if (tasks_ready()) next = std::min(next, task_retry_at_);
                changed_.wait_until(lock, next);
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
            if (task_due) {
                const Task task = tasks_.front();
                tasks_.pop_front();
                uploading_ = true;
                lock.unlock();
                Answer answer = perform(config, task);
                lock.lock();
                uploading_ = false;
                if (stopping_) break;
                if (cancel_) continue;
                if (answer.candidate) candidate_ = std::move(answer.candidate);
                news_.insert(news_.end(), answer.news.begin(), answer.news.end());
                bounties_.insert(bounties_.end(), answer.bounties.begin(), answer.bounties.end());
                if (answer.again) {  // (a result or a taking back: they must arrive)
                    tasks_.push_front(task);
                    task_retry_at_ = Clock::now() + kFirstWait;
                }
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

    struct Answer {
        std::optional<Candidate> candidate;
        std::vector<std::string> news;
        std::vector<Candidate> bounties;
        bool again = false;
    };

    // One request about teams and invasions, as the account (made, or made again, as needed).
    std::optional<http::Response> ask(const Config& c, const char* method, const char* path, const std::string& body) {
        for (int tries = 0; tries < 2; ++tries) {
            Account account;
            if (join(c, account)) return std::nullopt;
            const auto r = request(c, method, path, account.secret, body);
            if (!r || r->status != 401) return r;
            Accounts all = read_accounts(account_file(c));  // (the server has forgotten us)
            all[c.server].id.clear();
            all[c.server].shared = false;  // (and with it our team)
            write_accounts(account_file(c), all);
        }
        return std::nullopt;
    }

    Answer perform(const Config& c, const Task& t) {
        Answer out;
        const std::string team = "{\"team\":" + json_string(t.text) + "}";
        std::optional<http::Response> r;
        switch (t.kind) {
        case Task::Share: {
            Account account;
            if (!join(c, account)) set_shared(c, true);  // (noted first: a lost answer still gets taken back)
            r = ask(c, "PUT", "/v1/team", team);
            if (r && r->status == 200) set_shared(c, true);  // (the account may have been made anew)
            break;
        }
        case Task::Unshare: r = ask(c, "DELETE", "/v1/team", ""); break;
        case Task::Candidates:  // (the strength needs numbers only: no names unless the team is shared)
            r = ask(c, "POST", "/v1/candidates", "{\"team\":" + json_string(invasion::without_names(t.text)) + "}");
            break;
        case Task::Bounties:
            r = ask(c, "POST", "/v1/bounties",
                    "{\"team\":" + json_string(invasion::without_names(t.text)) + ",\"count\":" + std::to_string(t.count) + "}");
            break;
        case Task::News: r = ask(c, "POST", "/v1/news", "{}"); break;
        case Task::Result:
            r = ask(c, "POST", "/v1/results", "{\"token\":" + json_string(t.text) + ",\"result\":\"" + (t.won ? "won" : "lost") + "\"}");
            break;
        }
        if (!r || r->status != 200) {
            std::fprintf(stderr, "online: %s\n", refusal(r).c_str());
            // (a 400 would only be answered the same way again)
            out.again = (t.kind == Task::Result || t.kind == Task::Unshare) && (!r || r->status != 400);
            return out;
        }
        if (t.kind == Task::Unshare) set_shared(c, false);
        if (t.kind == Task::Candidates) {
            auto found = parse_candidates(r->body);
            if (!found.empty()) {  // (the server sends them in random order)
                out.candidate = std::move(found.front());
                out.candidate->run = t.run;
            }
        }
        if (t.kind == Task::Bounties) out.bounties = parse_bounties(r->body);
        if (t.kind == Task::News) {
            out.news = parse_news(r->body);
            for (const std::string& line : out.news) std::fprintf(stderr, "online: news: %s\n", line.c_str());
        }
        return out;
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
    std::deque<Task> tasks_;
    std::optional<Candidate> candidate_;
    std::vector<Candidate> bounties_;
    std::vector<std::string> news_;
    Clock::time_point task_retry_at_{};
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
void entered_dungeon(std::string run, std::string team, bool ask_candidates, int ask_bounties) {
    client().entered_dungeon(std::move(run), std::move(team), ask_candidates, ask_bounties);
}
std::vector<Candidate> take_bounties() { return client().take_bounties(); }
std::optional<Candidate> take_candidate() { return client().take_candidate(); }
void result(const std::string& token, bool won) { client().result(token, won); }
std::vector<std::string> take_news() { return client().take_news(); }
void shutdown() { client().stop(); }

}  // namespace online
