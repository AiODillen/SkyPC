// The program's one online client: builds the skyonline::Service from the `net.*` settings and the data folder, keeps it
// in step with them, and stops it at quit. The Online window (online_window.cpp) talks to it through snapshot()/post();
// the play wiring (relay link, presence) gets the Service itself from service().
//
// Nothing is contacted unless the player turned online play on (net.enabled) and entered a server. Starting, stopping,
// restarting and a recovery import run on a background thread: no call here waits for the network.
//
// All functions are for ONE thread, the game (UI) thread.
#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../skyonline/service.hpp"

struct Settings;

namespace netapp {

// --online-fake[=upgrade|rejected|guest]: the window shows a canned snapshot and its commands only change that. No server,
// no network, no files. Set before the UI starts. Guest: the player is in someone's game.
enum class Fake { None, Full, Upgrade, Rejected, Guest };
void set_fake(Fake mode);
bool fake();
// --online-fake: how often each kind of command (and "kick") was sent. The window shows it as attributes ("sent-refresh")
// for the UI tests.
const std::map<std::string, int>& fake_sent();

// The ROM being played (its game code and SHA-1), told by the program when it loads the game.
void set_rom(const std::string& game_code, const std::string& sha1);
std::string rom_id();    // "<eu|us|jp>-<sha1>", or "" before a game was loaded (--online-fake: a made-up one)
std::string build_id();  // this program, as the party finder compares it

// Every UI frame: starts, stops or restarts the service to match `settings`, and hands it the live options. `allowed` is
// false in runs that are not the player's own play (a bug dump replay, --read-only-save, ...): nothing is started then.
void tick(const Settings& settings, const std::filesystem::path& data_dir, bool allowed);
// At quit: stops the service (the bounded goodbye of Service::stop, a few seconds at most) and joins every thread.
void shutdown();

// The running service, or null (off, starting, restarting, --online-fake). Ask again every frame: after a settings change
// or an import it is another one (a kept pointer stays valid, but that service is stopped). The play wiring uses
// take_grants(), tag_of(), note_peer_key(), pin_blocked() and set_status() on it, and data_dir() for the link's files.
std::shared_ptr<skyonline::Service> service();
const std::filesystem::path& data_dir();

// The service's snapshot; without one, state Off (or Connecting while it starts) with the reason in `message`.
skyonline::Snapshot snapshot();
// False if it was not sent: the service is restarting (take_notice() then says to try again) or there is none.
bool post(skyonline::Command command);

// The players in the player's own room. The window can name and kick them once the play wiring installed these.
struct Member {
    int slot = 0;
    std::string tag;  // "" while unknown
};
struct RoomHooks {
    std::function<std::vector<Member>()> members;
    std::function<void(int slot)> kick;
    std::function<void()> leave;  // "Leave" on a changed-key warning: leave the room
};
void set_room_hooks(RoomHooks hooks);
std::vector<Member> members();
void kick(int slot);
void leave_room();

bool has_account_key();  // there is a key on this computer (online play on or not)
// The recovery text of the account on this computer. IT IS THE ACCOUNT: show it only when the player asked, never log it.
std::optional<std::string> export_recovery(std::string& error);
// Replaces the account on this computer with the one in `text` (in the background; the service restarts). The outcome
// shows up as take_notice().
void import_recovery(std::string text);
std::string take_notice(bool* failed = nullptr);  // one message for the player ("" if none)

// Asks the server of `settings` for a registration challenge (one request, only on the player's request, and only in a
// run that may use the service: tick's `allowed`).
void test_connection(const Settings& settings);
std::string connection_result();  // "", "Testing..." or the outcome

}  // namespace netapp
