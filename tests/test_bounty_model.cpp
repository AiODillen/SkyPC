// The bounty state, its string, which job takes a team and the file beside the save (bounty_model.hpp, bounty_store.hpp).
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "bounty_model.hpp"
#include "bounty_store.hpp"

#undef NDEBUG
#include <cassert>

using namespace bounty;

namespace {
const std::string kTeam = "1/5370696b65/94.30.100.40.50.30.30.200.000000000000000000.20..254-0-0-100";
// a leader and two followers
const std::string kThree = kTeam + "/6.30.100.40.50.30.30.200.000000000000000000.0..53-0-80-100/149.30.100.40.50.30.30.200.000000000000000000.0..53-0-80-100";
const std::string kToken(32, 'a');
const Job kJob{4, 10, 0, 3, 5, 12345, 81, 94};
const Job kKept{0, 10, 0, 3, 5, 12345, 81, 94};  // (a stored job keeps no status)

State full() {
    State s;
    s.made_today = true;
    s.list.push_back({kKept, kToken, 73, true, kThree});
    s.list.push_back({{0, 10, 0, 7, 2, -4, 25, 694}, std::string(32, 'b'), 0, false, kTeam});
    s.run = Run{uint16_t(3 << 8 | 5), true, kToken, {{4000000000u, 20}, {7, 0}}, 2};
    return s;
}

void state_round_trip() {
    for (const State& s : {State{}, full()}) {
        const std::string text = encode(s);
        assert(text.find(' ') == std::string::npos);
        const auto back = parse(text);
        assert(back && *back == s);
    }
    State s = full();
    s.run->up.clear();
    assert(parse(encode(s)) == s);
    assert(encode(State{}) == "1;0;;");
}

void state_rejects() {
    const std::string good = "1;1;10,3,5,81,94,12345," + kToken + ",73,1," + kThree + ";773,1," + kToken + ",7:0,2";
    assert(parse(good));
    const auto with = [&](const std::string& from, const std::string& to) {
        std::string t = good;
        const size_t at = t.find(from);
        assert(at != std::string::npos);
        return t.replace(at, from.size(), to);
    };
    for (const std::string& bad : {
             std::string(), std::string("1;0;"), with("1;1;", "2;1;"), with("1;1;", "1;2;"), with("10,3,5", "12,3,5"),
             with("10,3,5", "10,0,5"), with("10,3,5", "10,256,5"), with("10,3,5", "10,3,0"), with("81,94", "81,0"),
             with("81,94", "81,1155"), with("81,94", "0,94"), with("12345", "2147483648"), with(kToken + ",73", "ab,73"),
             with(",73,1,", ",1400,1,"), with(",73,1,", ",73,2,"), with(kThree, "1/00"), with(kThree, kTeam)  /* two waiting in a team of one */, with("773,1", "65536,1"),
             with("773,1", "773,2"), with("7:0,2", "7:1400,2"), with("7:0,2", "7,2"), with("7:0,2", "1:0*2:0*3:0*4:0*5:0,0"),
             with("7:0,2", "7:0,4"), good + ";", good + " ", " " + good}) {
        if (parse(bad)) std::fprintf(stderr, "accepted: %s\n", bad.c_str()), assert(false);
    }
    State s;
    for (int i = 0; i < 9; ++i) s.list.push_back({kKept, kToken, 0, false, kTeam});
    assert(!parse(encode(s)));
    s.list.resize(8);
    assert(parse(encode(s)));
    assert(!parse("1;0;" + std::string(20001, '1') + ";"));
}

void candidates() {
    const std::pair<uint16_t, std::vector<uint16_t>> table[] = {
        {25, {25}},        {205, {205, 201}}, {381, {381, 379}}, {420, {420, 418}},      {461, {461, 460}},
        {535, {535, 534}}, {536, {536, 529}}, {279, {279, 278}}, {384, {384, 383}},      {694, {694, 94}},
        {805, {805, 801, 201}}};
    for (const auto& [species, want] : table) {
        if (species_candidates(species) != want) std::fprintf(stderr, "candidates %u\n", unsigned(species)), assert(false);
    }
}

void choose_first_plain_arrest_in_cleared_dungeon() {
    const std::vector<Job> board = {{4, 10, 0, 9, 1, 1, 81, 25},   // not cleared
                                    {4, 10, 4, 3, 1, 1, 81, 25},   // an escort (4-7: escort, fleeing, hideout, Monster House)
                                    {4, 11, 0, 3, 1, 1, 81, 25},   // a challenge
                                    {5, 10, 0, 3, 1, 1, 81, 25},   // not on the board
                                    {4, 10, 3, 3, 2, 1, 81, 25},   // (0-3 are the ordinary arrest, by difficulty)
                                    {4, 10, 0, 3, 3, 1, 81, 25}};
    assert(choose(board, [](uint8_t d) { return d == 3; }) == 4u);
}

void choose_none() {
    const auto cleared = [](uint8_t d) { return d == 3; };
    assert(!choose(std::vector<Job>{}, cleared));
    assert(!choose(std::vector<Job>(8), cleared));
    assert(!choose(std::vector<Job>{{4, 11, 0, 3, 1, 1, 81, 25}, {4, 10, 7, 3, 1, 1, 81, 25}, {4, 10, 0, 9, 1, 1, 81, 25}}, cleared));
}

void prune_keeps_job_on_either_list() {
    State s = full();
    std::vector<Job> board{kJob}, accepted{s.list[1].job};
    accepted[0].status = 7;  // (status is not part of the job's identity)
    prune(s, board, accepted);
    assert(s.list.size() == 2);
    prune(s, {}, accepted);
    assert(s.list.size() == 1 && s.list[0].job.dungeon == 7);
    assert(!s.run);  // (its bounty is gone)
    Job other = s.list[0].job;
    other.description = 5;
    prune(s, std::vector<Job>{other}, {});
    assert(s.list.empty());
}

void failed_only_attempted_and_not_completed() {
    State s;
    const auto job = [](uint8_t status, uint8_t floor) { return Job{status, 10, 0, 3, floor, 1, 81, 25}; };
    for (uint8_t f = 1; f <= 4; ++f) s.list.push_back({job(4, f), kToken, 0, f != 2, kTeam});
    // slot 0: attempted, accepted; 1: not attempted; 2: completed; 3: empty; 4: attempted, suspended; 5: a stranger
    const std::vector<Job> accepted{job(5, 1), job(5, 2), job(7, 3), Job{}, job(4, 4), job(5, 9)};
    assert((failed(s, accepted) == std::vector<size_t>{4, 0}));
}

const Job kLetter{4, 11, 0, 1, 3, 0x8d330b, 58, 57, 83};

State with_challenge() {
    State s;
    s.list.push_back({kKept, kToken, 73, true, kThree});
    Bounty c{{0, 11, 0, 1, 3, 0x8d330b, 6, 94, 130}, std::string(32, 'c'), 0, false, kThree};
    c.original = {58, 57, 83};
    s.list.push_back(c);
    return s;
}

std::string challenge_entry() { return "11,1,3,6,94,9253643," + kToken + ",73,0," + kThree + ",130,58,57,83"; }

void challenge_round_trip() {
    const State s = with_challenge();
    const std::string text = encode(s);
    assert(parse(text) == s);
    const std::string arrest = text.substr(4, text.find('+') - 4);
    assert(std::count(arrest.begin(), arrest.end(), ',') == 9);  // (as before: 10 fields)
    assert(parse("1;0;" + challenge_entry() + ";"));
}

void challenge_rejects() {
    const std::string good = challenge_entry();
    const auto bad = [&](const std::string& from, const std::string& to) {
        std::string t = good;
        const size_t at = t.rfind(from);
        assert(at != std::string::npos);
        t.replace(at, from.size(), to);
        if (parse("1;0;" + t + ";")) std::fprintf(stderr, "accepted: %s\n", t.c_str()), assert(false);
    };
    bad(",83", "");
    bad(",83", ",83,1");
    bad(",130,58,57,83", ",0,58,57,83");
    bad(",130,58,57,83", ",1155,58,57,83");
    bad(",58,57,83", ",0,57,83");
    bad(",58,57,83", ",58,1155,83");
    bad(",57,83", ",57,0");
    bad(kThree, kTeam);  // (a letter needs three)
    bad("11,1,3", "12,1,3");
    bad("11,1,3", "10,1,3");  // (an arrest entry has 10 fields)
}

void letters() {
    assert(open_letter(kLetter));
    for (const Job& j : {Job{5, 11, 0, 1, 3, 1, 58, 57, 83}, Job{4, 11, 1, 1, 3, 1, 58, 57, 83}, Job{4, 10, 0, 1, 3, 1, 58, 57, 83},
                         Job{4, 11, 0, 0, 3, 1, 58, 57, 83}, Job{4, 11, 0, 1, 0, 1, 58, 57, 83}, Job{4, 11, 0, 1, 3, 1, 0, 57, 83},
                         Job{4, 11, 0, 1, 3, 1, 58, 0, 83}, Job{4, 11, 0, 1, 3, 1, 58, 57, 0}})
        assert(!open_letter(j));
}

// Owner (2026-12-09): a lost challenge is lost, as for a wanted team (the dungeon is random each time, the same encounter
// does not come again).
void attempted_challenges_are_failed() {
    State s = with_challenge();
    Job j = s.list[1].job;
    j.status = 5;
    assert(failed(s, std::vector<Job>{j}).empty());  // (not tried yet)
    s.list[1].attempted = true;
    assert((failed(s, std::vector<Job>{j}) == std::vector<size_t>{0}));
    j.status = kStatusCompleted;
    assert(failed(s, std::vector<Job>{j}).empty());  // (won)
}

void same_looks_at_backup() {
    Job other = kLetter;
    other.backup = 84;
    assert(kLetter.same(kLetter) && !kLetter.same(other));
}

void store_round_trip_and_bad_file() {
    const auto dir = std::filesystem::temp_directory_path() / "skypc-test-bounty";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto file = dir / "x.sav.bounty";
    Store s;
    assert(s.load(file) && !s.find("0123456789abcdef") && s.ready().empty());
    const std::string line = kToken + " 73 " + kTeam;
    s.commit("0123456789abcdef", encode(full()), {line});
    for (int i = 0; i < 20; ++i) s.commit("00000000000000" + std::to_string(10 + i), "1;0;;", {line});
    assert(s.write(file));
    Store t;
    assert(t.load(file));
    assert(!t.find("0123456789abcdef"));  // (only the last 16 saves)
    assert(t.find("0000000000000029") == "1;0;;");
    assert(t.ready() == std::vector<std::string>{line});
    for (const char* bad : {"skypc-bounty 1\n", "skypc-bounty 1\nS 0123456789abcdef 2;0;;\nend\n",
                            "skypc-bounty 1\nR zz 73 1/00\nend\n", "nonsense\nend\n"}) {
        std::ofstream(file) << bad;
        Store u;
        assert(!u.load(file) && u.ready().empty());
        assert(std::filesystem::exists(file.string() + ".bad") && !std::filesystem::exists(file));
    }
    std::filesystem::remove_all(dir);
}
}  // namespace

int main() {
    state_round_trip();
    state_rejects();
    candidates();
    choose_first_plain_arrest_in_cleared_dungeon();
    choose_none();
    prune_keeps_job_on_either_list();
    failed_only_attempted_and_not_completed();
    store_round_trip_and_bad_file();
    challenge_round_trip();
    challenge_rejects();
    letters();
    attempted_challenges_are_failed();
    same_looks_at_backup();
    std::puts("ok");
}
