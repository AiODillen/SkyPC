#include "online_app.hpp"

#include "online_text.hpp"

#include "../http.hpp"
#include "../report.hpp"
#include "../settings.hpp"
#include "../skyonline/identity.hpp"
#include "ui.hpp"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

namespace netapp {
namespace {

using skyonline::Command;
using skyonline::Identity;
using skyonline::Service;
using skyonline::ServiceState;
using skyonline::Snapshot;
namespace fs = std::filesystem;

// What the service was (or is to be) built from. An empty server: no service.
struct Want {
    std::string server, audience;
    fs::path dir;
    bool operator==(const Want&) const = default;
};

// One background step: stop the old service, import a key if asked, start the new one.
struct Job {
    std::thread thread;
    std::atomic<bool> done{false};
    Want want;      // empty server: only stop (and import)
    fs::path dir;   // the data folder
    std::shared_ptr<Service> result;
    std::string error, notice;
    bool imports = false, failed = false;  // it replaces the key; `notice` reports a failure
    ~Job() {  // (an exit without shutdown() must not end in std::terminate)
        if (thread.joinable()) thread.join();
    }
};

struct ConnectionTest {
    ~ConnectionTest() {
        cancel = true;
        if (thread.joinable()) thread.join();
    }
    std::thread thread;
    std::atomic<bool> cancel{false}, done{false};
    std::mutex m;
    std::string result;
};

struct State {
    Fake fake = Fake::None;
    Snapshot fake_snap;
    std::vector<Member> fake_members;
    std::map<std::string, int> fake_sent;
    bool fake_refresh = false;  // a listing answer on its way: it arrives with the next tick, as a real one does later

    std::string rom;
    fs::path dir;  // the data folder, as of the last tick
    Want running;  // what `service` was built from (a failed start too: it is not retried every frame)
    std::shared_ptr<Service> service;
    std::unique_ptr<Job> job;
    std::optional<std::string> pending_import;
    std::string off_reason = "Online play is off.";
    std::string error, notice;
    bool notice_failed = false;
    bool allowed = false;  // as of the last tick
    skyonline::ServiceOptions options;
    RoomHooks hooks;
    std::unique_ptr<ConnectionTest> test;
    std::set<std::string> told;  // join requests and invitations the player has been told of
    unsigned ticks = 0;
};

State& state() {
    static State s;
    return s;
}

std::string agent() {
    const std::string v = report::version();
    return "SkyPC/" + v.substr(0, v.find(' '));
}

skyonline::ServiceOptions options_of(const Settings& s, const std::string& rom) {
    skyonline::ServiceOptions o;
    o.auto_accept = s.net_auto_accept;
    o.appear_offline = s.net_appear_offline;
    o.join_policy = s.net_join_policy == NetJoinPolicy::Anyone ? skyonline::JoinPolicy::Anyone
                    : s.net_join_policy == NetJoinPolicy::Ask  ? skyonline::JoinPolicy::Ask
                                                               : skyonline::JoinPolicy::Friends;
    o.region = rom.size() > 2 ? rom.substr(0, 2) : "eu";
    return o;
}

// (job thread)
void run_job(Job& job, std::shared_ptr<Service> old, std::optional<std::string> import, skyonline::ServiceOptions options, std::string build,
             std::string agent_name) {
    if (old) old->stop();
    old.reset();
    std::error_code ec;
    if (import) {
        const skyonline::Bytes text(import->begin(), import->end());
        std::string error;
        // (a notice, not the page's error line: that one is dropped with online play off)
        if (!Identity::import_recovery(text, job.dir, error, true)) job.notice = "Import failed: " + error, job.failed = true;
        else job.notice = error.empty() ? "Account imported." : "Account imported, but: " + error;
    }
    if (job.want.server.empty()) return;
    std::string error;
    auto identity = Identity::load_or_create(job.dir, error);
    if (!identity) {
        job.error = "The account key cannot be used: " + error;
        return;
    }
    const fs::path scratch = job.dir / "online_scratch";  // curl reads request bodies from files here
    fs::create_directories(scratch, ec);
    fs::permissions(scratch, fs::perms::owner_all, ec);

    skyonline::ApiConfig api;
    api.base_url = job.want.server;
    api.audience = job.want.audience;
    api.build_header = std::move(build);
    api.agent = std::move(agent_name);
    api.scratch = scratch;

    skyonline::ServiceDeps deps;
    deps.make_api = skyonline::default_api_factory(std::move(api));
    deps.identity = std::move(identity);
    deps.pins = std::make_unique<skyonline::Pins>(job.dir);
    deps.options = std::move(options);
    deps.data_dir = job.dir;
    job.result = std::make_shared<Service>(std::move(deps));
    job.result->start();
}

// The canned data of --online-fake. The names with markup and invisible characters are on purpose: they must show clean.
Snapshot fake_snapshot(Fake mode) {
    Snapshot s;
    s.state = ServiceState::Online;
    s.own_tag = "Eevee#4821";
    s.friends = {
        {"Riolu#1111", "joinable", std::nullopt, std::nullopt},
        {"<b>Zor\xe2\x80\xaeua\xe2\x80\x8b#5005", "online", std::nullopt, std::nullopt},
        {"Chikorita#2002", "in_dungeon", std::nullopt, 3},
        {"Pikachu#3003", "in_town", std::nullopt, std::nullopt},
        {"Mudkip#4004", "offline", 90000, std::nullopt},
    };
    s.incoming_requests = {"Shinx#7007"};
    s.outgoing_requests = {"Vulpix#8008"};
    s.invites = {{"00112233445566778899aabbccddeeff", "Riolu#1111"}};
    const std::string build = build_id(), rom = rom_id();
    skyonline::Listing a;
    a.id = std::string(32, 'a'), a.preset = 1, a.tags = {0, 4}, a.place = 0, a.slots = 3, a.free = 2;
    a.build = build, a.rom = rom, a.friend_ = true, a.age_s = 40, a.tag = "Riolu#1111";
    skyonline::Listing b = a;
    b.id = std::string(32, 'b'), b.preset = 8, b.tags = {1, 3, 9}, b.place = 12, b.free = 1, b.friend_ = false, b.tag.reset(), b.age_s = 310;
    skyonline::Listing c = a;
    c.id = std::string(32, 'c'), c.preset = 9, c.tags = {0}, c.free = 0, c.friend_ = false, c.tag = "Totodile#9009";
    skyonline::Listing d = a;
    d.id = std::string(32, 'd'), d.preset = 6, d.tags = {}, d.place = 5, d.build = "1", d.friend_ = false, d.tag.reset();
    s.listings = {a, b, c, d};
    s.listings_loaded = true;
    s.pin_changed = {{"Pikachu#3003", "1a2b 3c4d 5e6f", "9f8e 7d6c 5b4a", {}}};
    if (mode == Fake::Upgrade) {
        Snapshot u;
        u.state = ServiceState::UpgradeRequired;
        u.own_tag = s.own_tag;
        u.message = "This version of SkyPC is too old for the online service. Please update to 0.7.0 or newer, then try again.";
        return u;
    }
    if (mode == Fake::Rejected) {
        s.state = ServiceState::Offline;
        s.message = "The server did not accept this account's key.";
        s.account_rejected = true;
        s.pins_reset = true;
        s.last_error = s.message;
        s.pin_changed.clear();
    }
    return s;
}

const char* command_name(Command::Type type) {
    using T = Command::Type;
    switch (type) {
        case T::FriendHide: return "hide";
        case T::Invite: return "invite";
        case T::ReportTag:
        case T::ReportListing: return "report";
        case T::RefreshListings: return "refresh";
        case T::AnswerJoin: return "answer";
        default: return "other";
    }
}

void fake_post(const Command& c) {
    using T = Command::Type;
    State& st = state();
    Snapshot& s = st.fake_snap;
    ++st.fake_sent[command_name(c.type)];
    const auto drop = [](std::vector<std::string>& v, const std::string& tag) { std::erase(v, tag); };
    switch (c.type) {
        case T::Register: s.own_tag = c.text + "#4821", s.state = ServiceState::Online; break;
        case T::DeleteAccount:
        case T::ForgetAccount: {
            Snapshot fresh;
            fresh.state = ServiceState::NeedsAccount;
            fresh.pin_changed = s.pin_changed;
            s = fresh;
            st.fake_members.clear();
            break;
        }
        case T::FriendAccept:
            drop(s.incoming_requests, c.text);
            s.friends.push_back({c.text, "online", std::nullopt, std::nullopt});
            break;
        case T::FriendRequest: s.outgoing_requests.push_back(c.text); break;
        case T::FriendRemove:
        case T::FriendBlock:
            drop(s.incoming_requests, c.text);
            drop(s.outgoing_requests, c.text);
            std::erase_if(s.friends, [&](const skyonline::Friend& f) { return f.tag == c.text; });
            break;
        case T::PublishListing:
            s.own_listing_id = std::string(32, 'e');
            s.own_listing_free = std::max(0, c.spec.slots - 1);
            s.muted_until_ms = 4102444800000;
            s.join_requests = {{std::string(32, '1'), "Totodile#9009", {}}, {std::string(32, '3'), "Psyduck#6006", {}}};
            st.fake_members = {{1, "Chikorita#2002"}};
            break;
        case T::RemoveListing:
            s.own_listing_id.clear(), s.own_listing_free = -1, s.join_requests.clear(), s.muted_until_ms.reset();
            st.fake_members.clear();
            break;
        case T::AnswerJoin:
            for (const auto& j : s.join_requests)
                if (j.id == c.text && c.flag) st.fake_members.push_back({int(st.fake_members.size()) + 1, j.tag});
            std::erase_if(s.join_requests, [&](const skyonline::JoinRequestEntry& j) { return j.id == c.text; });
            break;
        case T::JoinListing: s.outgoing_joins.push_back({std::string(32, '2'), skyonline::OutgoingJoin::State::Waiting}); break;
        case T::AcceptInvite: std::erase_if(s.invites, [&](const skyonline::InviteEntry& i) { return i.room == c.text; }); break;
        case T::AcceptPinChange: std::erase_if(s.pin_changed, [&](const skyonline::PinChange& p) { return p.tag == c.text; }); break;
        case T::RefreshListings: st.fake_refresh = true; break;
        default: break;
    }
    s.revision++;
}

}  // namespace

void set_fake(Fake mode) {
    State& st = state();
    st.fake = mode;
    if (mode != Fake::None) st.fake_snap = fake_snapshot(mode);
}

bool fake() { return state().fake != Fake::None; }
const std::map<std::string, int>& fake_sent() { return state().fake_sent; }

void set_rom(const std::string& game_code, const std::string& sha1) {
    const char last = game_code.empty() ? 'P' : game_code.back();
    state().rom = std::string(last == 'E' ? "us" : last == 'J' ? "jp" : "eu") + "-" + sha1;
}

std::string rom_id() { return fake() ? "eu-" + std::string(40, '0') : state().rom; }

std::string build_id() {
    const std::string v = report::version();  // "0.6.9-3-alpha (v0.6.9-3-alpha-5-g1a2b3c4)"
    const std::size_t open = v.find(" (");
    if (open == std::string::npos) return netui::build_id_of(v, "");
    return netui::build_id_of(v.substr(0, open), v.substr(open + 2, v.find(')', open) - open - 2));
}

// Somebody asks to join, a friend invites: said once each, whatever the player is looking at.
static void tell_news(State& st) {
    const Snapshot s = st.service->snapshot();
    std::set<std::string> now;
    const auto once = [&](const std::string& key, const char* title, const std::string& tag, const char* what) {
        now.insert(key);
        if (st.told.count(key)) return;
        std::string text = netui::clean_text(tag, 40) + what;  // (a tag is another player's words)
        if (!text.empty() && text.front() == '<') text.insert(0, " ");
        ui::push_toast({"info", title, std::move(text), std::chrono::seconds(8)});
    };
    for (const auto& j : s.join_requests) once("join:" + j.id, "Join request", j.tag, " asks to join your game (Online, My game).");
    for (const auto& i : s.invites) once("invite:" + i.room, "Invitation", i.tag, " invites you (Online, Friends).");
    st.told = std::move(now);
}

void tick(const Settings& settings, const fs::path& data_dir, bool allowed) {
    State& st = state();
    if (st.fake != Fake::None) {
        if (std::exchange(st.fake_refresh, false)) {  // (the server shuffles every answer)
            std::reverse(st.fake_snap.listings.begin(), st.fake_snap.listings.end());
            st.fake_snap.revision++;
        }
        return;
    }
    st.dir = data_dir;
    st.allowed = allowed;
    if (st.job) {
        if (!st.job->done) return;
        st.job->thread.join();
        st.service = std::move(st.job->result);
        st.running = st.job->want;
        st.error = st.job->error;
        if (!st.job->notice.empty()) st.notice = st.job->notice, st.notice_failed = st.job->failed;
        st.job.reset();
    }
    Want want;
    if (!allowed) st.off_reason = "Online play is not available in this run.";
    else if (!settings.net_enabled) st.off_reason = "Online play is off. Turn it on under Settings.";
    else if (settings.net_server.empty() || !valid_net_server(settings.net_server)) st.off_reason = "Enter a server address under Settings.";
    else if (net_audience_of(settings).empty()) st.off_reason = "Enter the server's signing name under Settings.";
    else if (data_dir.empty()) st.off_reason = "There is no data folder to keep the account in.";
    else {
        want = {settings.net_server, net_audience_of(settings), data_dir};
        st.off_reason.clear();
    }
    st.options = options_of(settings, st.rom);
    if (want.server.empty()) st.error.clear();
    if (want != st.running || st.pending_import) {
        st.job = std::make_unique<Job>();
        st.job->want = want;
        st.job->dir = data_dir;
        st.job->imports = st.pending_import.has_value();
        Job* job = st.job.get();
        job->thread = std::thread([job, old = std::move(st.service), import = std::move(st.pending_import), options = st.options,
                                   build = build_id(), name = agent()]() mutable {
            run_job(*job, std::move(old), std::move(import), std::move(options), std::move(build), std::move(name));
            job->done = true;
        });
        st.pending_import.reset();
        st.service.reset();
        return;
    }
    if (st.service) st.service->set_options(st.options);
    if (st.service && ++st.ticks % 16 == 0) tell_news(st);
}

void shutdown() {
    State& st = state();
    if (st.job) {
        st.job->thread.join();
        st.service = std::move(st.job->result);
        st.job.reset();
    }
    if (st.service) st.service->stop();
    st.service.reset();
    st.running = {};
    st.hooks = {};
    if (st.test) {
        st.test->cancel = true;
        st.test->thread.join();
        st.test.reset();
    }
}

std::shared_ptr<Service> service() { return state().service; }
const fs::path& data_dir() { return state().dir; }

Snapshot snapshot() {
    State& st = state();
    if (st.fake != Fake::None) return st.fake_snap;
    Snapshot s;
    if (st.service) {
        s = st.service->snapshot();
    } else if (st.job && !st.job->want.server.empty()) {
        s.state = ServiceState::Connecting;
    } else {
        s.message = st.off_reason;
    }
    if (s.last_error.empty()) s.last_error = st.error;
    return s;
}

bool post(Command command) {
    State& st = state();
    if (st.fake != Fake::None) {
        fake_post(command);
        return true;
    }
    if (st.service) {
        st.service->post(std::move(command));
        return true;
    }
    if (st.job && !st.job->want.server.empty()) st.notice = "Online play is restarting. Try again in a moment.", st.notice_failed = true;
    return false;
}

void set_room_hooks(RoomHooks hooks) { state().hooks = std::move(hooks); }

std::vector<Member> members() {
    State& st = state();
    if (st.fake != Fake::None) return st.fake_members;
    return st.hooks.members ? st.hooks.members() : std::vector<Member>{};
}

void kick(int slot) {
    State& st = state();
    if (st.fake != Fake::None) {
        ++st.fake_sent["kick"];
        std::erase_if(st.fake_members, [slot](const Member& m) { return m.slot == slot; });
    } else if (st.hooks.kick) {
        st.hooks.kick(slot);
    }
}

void leave_room() {
    if (state().hooks.leave) state().hooks.leave();
}

bool has_account_key() {
    std::error_code ec;
    return !state().dir.empty() && fs::exists(state().dir / "online_key.bin", ec);
}

std::optional<std::string> export_recovery(std::string& error) {
    State& st = state();
    if (st.fake != Fake::None)
        return "SKYPC-RECOVERY-1\nFAKEK-EYFAK-EKEYF-AKEKE-YFAKE-KEYFA-KEKEY-FAKEK\nNOTAR-EALKE-YNOTA-REALK-EY234-56723-45672-34567\nEND\n";
    if (st.pending_import || (st.job && st.job->imports)) {
        error = "An account is being imported. Try again in a moment.";
        return std::nullopt;
    }
    // (load_or_create would make a new key where there is none)
    if (!has_account_key()) {
        error = "There is no account key on this computer.";
        return std::nullopt;
    }
    const auto identity = Identity::load_or_create(st.dir, error);
    if (!identity) return std::nullopt;
    const skyonline::Bytes text = identity->export_recovery();
    return std::string(text.begin(), text.end());
}

void import_recovery(std::string text) {
    State& st = state();
    if (st.fake != Fake::None) st.notice = "Account imported (fake: nothing was written).", st.notice_failed = false;
    else st.pending_import = std::move(text);
}

std::string take_notice(bool* failed) {
    if (failed) *failed = state().notice_failed;
    return std::exchange(state().notice, {});
}

void test_connection(const Settings& settings) {
    State& st = state();
    if (st.test && !st.test->done && st.fake == Fake::None) return;  // one at a time
    if (st.test) st.test->thread.join();
    st.test = std::make_unique<ConnectionTest>();
    ConnectionTest* t = st.test.get();
    std::string problem;
    if (st.fake != Fake::None) problem = "The server answers. (fake: nothing was sent)";
    else if (!st.allowed) problem = "Online play is not available in this run.";
    else if (st.dir.empty() || settings.net_server.empty() || !valid_net_server(settings.net_server)) problem = "Enter a server address first.";
    if (!problem.empty()) {
        t->result = problem;
        t->done = true;
        t->thread = std::thread([] {});
        return;
    }
    http::Request r;
    r.method = "GET";
    r.url = settings.net_server + "/v1/register/challenge";
    r.agent = agent();
    r.max_body = 4096;
    r.timeout_s = 10;
    r.scratch = st.dir;
    t->thread = std::thread([t, r = std::move(r)] {
        const auto answer = http::send(r, &t->cancel);
        std::string text = !answer                 ? "No answer from the server."
                           : answer->status == 200 ? "The server answers."
                                                   : "The server answered with status " + std::to_string(answer->status) + ".";
        std::lock_guard<std::mutex> lk(t->m);
        t->result = std::move(text);
        t->done = true;
    });
}

std::string connection_result() {
    State& st = state();
    if (!st.test) return {};
    if (!st.test->done) return "Testing...";
    std::lock_guard<std::mutex> lk(st.test->m);
    return st.test->result;
}

}  // namespace netapp
