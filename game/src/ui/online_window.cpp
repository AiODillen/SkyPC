// The Online window (online_window.hpp). Five tabs, each a list on the left and what can be done with the chosen row on
// the right, as in the settings window. A tab is built again when what it lists changes (signature()); the chosen row and
// the focus are found again by what they stand for, not by their place in the list, so that an action button can never
// move over to another player.
#include "online_window.hpp"

#include "app.hpp"
#include "file_dialog.hpp"
#include "modal.hpp"
#include "online_app.hpp"
#include "online_text.hpp"
#include "pane.hpp"
#include "select_button.hpp"
#include "string_button.hpp"
#include "ui.hpp"
#include "window.hpp"

#include "../settings.hpp"
#include "../skyonline/identity.hpp"

#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <chrono>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ui {
namespace {

using netui::clean_text;
using skyonline::Command;
using skyonline::ServiceState;
using skyonline::Snapshot;

constexpr std::size_t kMessageChars = 200, kTagChars = 40, kRecoveryBytes = 4096;

Settings& cfg() { return *app().settings; }

void save_cfg() {
    if (app().settings_changed) app().settings_changed();
    if (app().save_settings) app().save_settings();
}

// A toast reads content that starts with '<' as markup, and tags may start with one: such text is never let through so.
// Messages still begin with our own words.
void note(const std::string& title, std::string text, const char* type = "info") {
    if (!text.empty() && text.front() == '<') text.insert(0, " ");
    push_toast({type, title, std::move(text), std::chrono::seconds(5)});
}

std::string trimmed(std::string s) {
    while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

// The service's snapshot with the open games in our own order (the server shuffles every answer): friends first, by id.
Snapshot fetch() {
    Snapshot s = netapp::snapshot();
    std::sort(s.listings.begin(), s.listings.end(), [](const skyonline::Listing& a, const skyonline::Listing& b) {
        return a.friend_ != b.friend_ ? a.friend_ : a.id < b.id;
    });
    return s;
}

std::string status_text(const skyonline::Friend& f) {
    if (f.status == "online") return "Online";
    if (f.status == "in_town") return "In town";
    if (f.status == "in_dungeon") return f.dungeon ? "In dungeon #" + std::to_string(*f.dungeon) : "In a dungeon";
    if (f.status == "joinable") return "Open game";
    return "Offline";
}

std::string place_text(int place) { return place == 0 ? "Town" : "Dungeon #" + std::to_string(place); }

std::string free_text(int free) {
    if (free < 0) return "-";
    return free == 0 ? "Full" : std::to_string(free) + " free";
}

std::string tags_text(const std::vector<int>& tags) {
    std::string out;
    for (const int t : tags) out += (out.empty() ? "" : ", ") + netui::tag_name(t);
    return out.empty() ? "None" : out;
}

const char* state_class(ServiceState s) {
    switch (s) {
        case ServiceState::Off: return "state-off";
        case ServiceState::Connecting: return "state-connecting";
        case ServiceState::NeedsAccount: return "state-needs-account";
        case ServiceState::Registering: return "state-registering";
        case ServiceState::Warmup: return "state-warmup";
        case ServiceState::Online: return "state-online";
        case ServiceState::Offline: return "state-offline";
        case ServiceState::UpgradeRequired: return "state-upgrade";
    }
    return "state-off";
}

std::string state_text(const Snapshot& s) {
    switch (s.state) {
        case ServiceState::Off: return "Off";
        case ServiceState::Connecting: return "Connecting...";
        case ServiceState::NeedsAccount: return "No account yet";
        case ServiceState::Registering: return "Creating your account (this can take a minute)...";
        case ServiceState::Warmup: return "The server is starting up...";
        case ServiceState::Online: return "Online as " + clean_text(s.own_tag, kTagChars);
        case ServiceState::Offline: return s.account_rejected ? "Account not accepted" : "Offline, trying again shortly";
        case ServiceState::UpgradeRequired: return "Update required";
    }
    return "";
}

class OnlineWindow : public Window {
public:
    OnlineWindow();

    void update() override;
    void hide(bool close) override;

private:
    enum class Page { Account, Friends, Find, Game, Settings };
    struct Panes {
        Pane& left;
        Pane& right;
    };
    struct Row {
        std::string key, id;  // what the row stands for, and its element id
        Component* component;
    };
    using Detail = std::function<void(Pane&)>;

    Panes open_page(Rml::Element* content, Page page, const char* id);
    void build_account(Rml::Element* content);
    void build_friends(Rml::Element* content);
    void build_find(Rml::Element* content);
    void build_game(Rml::Element* content);
    void build_settings(Rml::Element* content);
    void header(Panes& p, Page page);
    bool needs_account(Panes& p);

    // ---- rows and actions ----
    SelectButton& row(Panes& p, const std::string& id, const std::string& key, const std::string& label,
                      std::function<Rml::String()> value, Detail detail, std::function<bool()> disabled = {});
    void text_row(Panes& p, const std::string& id, const std::string& label, std::function<Rml::String()> value,
                  std::function<void(std::string)> commit, const std::string& help, int max);
    Button& action(Pane& pane, const std::string& id, const std::string& label, std::function<void()> fn,
                   std::function<bool()> disabled = {});
    Button& button_row(Panes& p, const std::string& id, const std::string& label, Detail detail, std::function<void()> fn,
                       std::function<bool()> disabled = {});
    void report_buttons(Pane& pane, const std::string& heading, std::function<Command(int)> command);
    void confirm(const std::string& title, const std::string& body, const std::string& yes, const std::string& id,
                 std::function<void()> fn, bool danger = false);

    void build_open_rows(Panes& p);
    void build_listing_rows(Panes& p);
    static int places();  // "Places for others": the choice, or what a shared story needs
    void build_members(Panes& p, const std::vector<netapp::Member>& members);
    void show_recovery();
    void confirm_recovery();
    void forget_account();
    void offer_backup();
    void import_from(bool clipboard);
    void open_game();
    void ask_listings();

    std::string signature(const Snapshot& s) const;
    void rebuild();
    void live_text();
    bool editing() const;
    Rml::Element* element(const std::string& id) const;

    bool mRebuilding = false;
    Page mShown = Page::Account;  // the tab the player is on
    // The service the list of open games was asked of (null: still to be asked): one that restarts meanwhile drops the
    // question, and the next one is asked again.
    const void* mListingsFrom = nullptr;
    Snapshot mSnap;
    std::string mSignature;
    std::vector<Row> mRows;
    std::string mSelected;  // the key of the row whose details are shown
    std::set<std::string> mDismissedPins;

    std::string mName;
    bool mNameEdited = false;
    // The last choices for "My game", kept while the program runs: an open game is shown with its title again after the
    // window was closed (the service's snapshot has only the listing's id).
    static inline int sPreset = 2, sSlots = 3;
    static inline std::set<int> sTags;
    static inline bool sFriendsOnly = true, sShowTag = true;
    // "Create account" was pressed: the recovery key is offered once, when the account is there (the window may have been
    // closed and opened again in between).
    static inline bool sOfferBackup = false;
};

OnlineWindow::OnlineWindow() {
    mRoot->SetClass("online-window", true);
    add_tab("Account", [this](Rml::Element* c) { build_account(c); });
    add_tab("Friends", [this](Rml::Element* c) { build_friends(c); });
    add_tab("Find a game", [this](Rml::Element* c) {
        // Only when the player chooses the tab: a page built again (the answer arrived, say) must not ask again.
        if (!mRebuilding) ask_listings();
        build_find(c);
    });
    add_tab("My game", [this](Rml::Element* c) { build_game(c); });
    add_tab("Settings", [this](Rml::Element* c) { build_settings(c); });
    static const char* const kIds[] = {"online-tab-account", "online-tab-friends", "online-tab-find", "online-tab-game",
                                       "online-tab-settings"};
    Rml::ElementList tabs;
    mRoot->QuerySelectorAll(tabs, "tab");
    for (std::size_t i = 0; i < tabs.size() && i < std::size(kIds); i++) tabs[i]->SetId(kIds[i]);
}

void OnlineWindow::hide(bool close) {
    if (app().save_settings) app().save_settings();
    Window::hide(close);
}

// ---- building ----

OnlineWindow::Panes OnlineWindow::open_page(Rml::Element* content, Page page, const char* id) {
    mShown = page;
    mSnap = fetch();
    mSignature = signature(mSnap);
    mRows.clear();
    Panes p{add_child<Pane>(content, Pane::Type::Controlled), add_child<Pane>(content, Pane::Type::Uncontrolled)};
    p.left.root()->SetId(id);
    header(p, page);
    return p;
}

void OnlineWindow::header(Panes& p, Page page) {
    auto* state = p.left.add_text(state_text(mSnap));
    state->SetId("online-state");
    state->SetClass("online-state", true);
    state->SetClass(state_class(mSnap.state), true);
    const auto line = [&](const std::string& id, const char* cls, const std::string& text) {
        auto* e = p.left.add_text(text);
        e->SetId(id);
        e->SetClass(cls, true);
    };
    if (mSnap.state == ServiceState::UpgradeRequired) {
        line("online-upgrade-message", "online-warning", clean_text(mSnap.message, kMessageChars));
        return;
    }
    if ((mSnap.state == ServiceState::Off || mSnap.state == ServiceState::Offline) && !mSnap.message.empty())
        line("online-message", "online-note", clean_text(mSnap.message, kMessageChars));
    if (!mSnap.last_error.empty() && mSnap.last_error != mSnap.message)
        line("online-error", "online-warning", clean_text(mSnap.last_error, kMessageChars));
    if (mSnap.pins_reset)
        line("online-pins-reset", "online-warning",
             "The saved keys of other players could not be read and were started again. Key changes before now go unnoticed.");
    if (!mSnap.pins_error.empty()) line("online-pins-error", "online-warning", clean_text(mSnap.pins_error, kMessageChars));

    // Another key than the one remembered for a tag: on every page until dealt with; "Leave" keeps it on Friends only.
    int n = 0;
    for (const auto& pin : mSnap.pin_changed) {
        if (page != Page::Friends && mDismissedPins.count(pin.tag + pin.new_fingerprint)) continue;
        const std::string tag = pin.tag, mark = pin.tag + pin.new_fingerprint;
        const std::string shown = clean_text(pin.tag, kTagChars);
        const std::string before = clean_text(pin.old_fingerprint), after = clean_text(pin.new_fingerprint);
        row(p, "online-pin-" + std::to_string(n++), "pin:" + mark, shown, [] { return Rml::String("Key changed!"); },
            [this, tag, mark, shown, before, after](Pane& pane) {
                pane.add_text(shown + " now uses another key than before. This happens after a new account, but it can also "
                                      "be someone pretending to be them. Ask them before you trust it.");
                pane.add_text("Old key: " + before)->SetClass("online-code", true);
                pane.add_text("New key: " + after)->SetClass("online-code", true);
                action(pane, "online-pin-trust", "Trust new key", [tag] { netapp::post(Command::accept_pin_change(tag)); });
                action(pane, "online-pin-leave", "Leave", [this, tag, mark] {
                    mDismissedPins.insert(mark);
                    // Only a room with this player in it is left: a warning about somebody else must not end the game.
                    const auto members = netapp::members();
                    if (std::any_of(members.begin(), members.end(), [&tag](const netapp::Member& m) { return m.tag == tag; }))
                        netapp::leave_room();
                    mSignature.clear();  // (built again, without the warning)
                });
            })
            .set_icon("warning");
    }
}

// The pages that need an account: without one they only say so.
bool OnlineWindow::needs_account(Panes& p) {
    if (mSnap.state == ServiceState::UpgradeRequired) return true;
    if (!mSnap.own_tag.empty()) return false;
    p.left.add_text(mSnap.state == ServiceState::Off ? "Online play must be on for this (Settings tab)."
                                                     : "Make an account first (Account tab).");
    return true;
}

void OnlineWindow::build_account(Rml::Element* content) {
    Panes p = open_page(content, Page::Account, "online-account");
    const Detail privacy = [](Pane& pane) {
        pane.add_section("Privacy");
        pane.add_text("The online server and its relay see your IP address, as any internet service does; the server does "
                      "not store it. Other players never get it: all game traffic goes through the relay.");
        pane.add_text("The account key on this computer is your identity online until you delete the account. Players see "
                      "your tag, friends also your status (online, town, dungeon, open game).");
    };
    privacy(p.right);
    if (mSnap.state == ServiceState::UpgradeRequired) return;
    const auto with_privacy = [privacy](std::string text) {
        return [privacy, text](Pane& pane) {
            pane.add_text(text);
            privacy(pane);
        };
    };

    const auto recovery_row = [&] {
        button_row(p, "online-recovery-show", "Show recovery key",
                   with_privacy("The recovery key brings this account to another computer. Whoever has it can be you."),
                   [this] { confirm_recovery(); });
    };

    if (mSnap.state == ServiceState::Registering) {
        button_row(p, "online-cancel-register", "Cancel", with_privacy("Stops creating the account."),
                   [] { netapp::post(Command::cancel_register()); });
        return;
    }
    if (!mSnap.own_tag.empty()) {
        const std::string tag = clean_text(mSnap.own_tag, kTagChars);
        row(p, "online-tag", "tag", "Your tag", [tag] { return Rml::String(tag); },
            with_privacy("Friends add you with this name and number."));
        if (mSnap.account_rejected) {
            auto* warning = p.left.add_text("The server does not accept this account. This can also be a wrong Server "
                                            "address or Signing name: check Settings first.");
            warning->SetClass("online-warning", true);
            button_row(p, "online-forget", "Forget this account",
                       with_privacy("Sets the account key on this computer aside, so that a new account can be made. Nothing "
                                    "is sent to the server."),
                       [this] { forget_account(); });
        }
        recovery_row();
        button_row(p, "online-delete", "Delete account",
                   with_privacy("Asks the server to delete your account. Deleting your account does not lift a ban."),
                   [this] {
                       confirm("Delete account",
                               "Your account, friends and games on the server are deleted, and the key on this computer. "
                               "Deleting your account does not lift a ban. Reports about the account are kept 30 days.",
                               "Delete", "online-delete-yes", [] { netapp::post(Command::delete_account()); }, true);
                   });
    } else if (mSnap.state == ServiceState::NeedsAccount) {
        if (!mNameEdited) {
            std::string hero = netapp::fake() ? "Eevee" : app().hero_name ? app().hero_name() : std::string();
            mName = clean_text(hero, 10);
        }
        text_row(p, "online-name", "Name", [this] { return Rml::String(mName); },
                 [this](std::string v) {
                     mName = std::move(v);
                     mNameEdited = true;
                 },
                 "1 to 10 letters or digits. The server adds a number: Name#1234.", 10);
        button_row(p, "online-create", "Create account",
                   with_privacy("Makes a key on this computer and registers it. No e-mail or password. Takes up to a "
                                "minute."),
                   [this] {
                       if (!mName.empty() && netapp::post(Command::registration(mName))) sOfferBackup = true;
                   },
                   [this] { return mName.empty(); });
    }
    // Online play off or restarting: the account is not shown, but its key can still be saved (before an import, say).
    if (mSnap.own_tag.empty() && mSnap.state != ServiceState::NeedsAccount && netapp::has_account_key()) recovery_row();
    button_row(p, "online-import-clipboard", "Import from clipboard",
               with_privacy("Brings an account here from its recovery key, copied to the clipboard."),
               [this] { import_from(true); });
    button_row(p, "online-import-file", "Import from a file",
               with_privacy("Brings an account here from a text file with its recovery key."), [this] { import_from(false); });
}

void OnlineWindow::build_friends(Rml::Element* content) {
    Panes p = open_page(content, Page::Friends, "online-friends");
    if (needs_account(p)) return;
    text_row(p, "online-add-friend", "Add a friend", [] { return Rml::String("Name#1234"); },
             [](std::string v) {
                 if (v.empty() || v == "Name#1234") return;
                 if (!netui::valid_tag_input(v)) return note("Add a friend", "Type the whole tag, like Riolu#1234.");
                 if (netapp::post(Command::friend_request(v))) note("Friend request", "Asking " + clean_text(v, kTagChars) + ".");
             },
             "Type your friend's tag. They have to accept.", 45);

    int n = 0;
    if (!mSnap.invites.empty()) p.left.add_section("Invitations");
    for (const auto& invite : mSnap.invites) {
        const std::string tag = invite.tag, room = invite.room, shown = clean_text(invite.tag, kTagChars);
        row(p, "online-invite-" + std::to_string(n++), "invite:" + room, shown,
            [] { return Rml::String("Invites you"); }, [this, tag, room, shown](Pane& pane) {
                pane.add_text(shown + " invites you to their game.");
                action(pane, "online-act-join", "Join", [room] { netapp::post(Command::accept_invite(room)); });
                report_buttons(pane, "Report " + shown, [tag](int r) { return Command::report_tag(tag, r); });
            });
    }
    n = 0;
    if (!mSnap.incoming_requests.empty()) p.left.add_section("Requests");
    for (const std::string& tag : mSnap.incoming_requests) {
        const std::string shown = clean_text(tag, kTagChars);
        row(p, "online-request-" + std::to_string(n++), "request:" + tag, shown,
            [] { return Rml::String("Asks you"); }, [this, tag, shown](Pane& pane) {
                pane.add_text(shown + " wants to be your friend.");
                action(pane, "online-act-accept", "Accept", [tag] { netapp::post(Command::friend_accept(tag)); });
                action(pane, "online-act-decline", "Decline", [tag] { netapp::post(Command::friend_remove(tag)); });
                action(pane, "online-act-block", "Block", [tag] { netapp::post(Command::friend_block(tag)); });
                report_buttons(pane, "Report " + shown, [tag](int r) { return Command::report_tag(tag, r); });
            });
    }

    p.left.add_section("Friends");
    if (mSnap.friends.empty()) p.left.add_text("No friends yet.")->SetClass("online-note", true);
    n = 0;
    for (const auto& f : mSnap.friends) {
        const std::string tag = f.tag, shown = clean_text(f.tag, kTagChars), status = status_text(f);
        const bool online = f.status != "offline";
        row(p, "online-friend-" + std::to_string(n++), "friend:" + tag, shown, [status] { return Rml::String(status); },
            [this, tag, shown, status, online](Pane& pane) {
                pane.add_text(shown + ": " + status);
                action(pane, "online-act-invite", "Invite to my game",
                       [tag, shown] {
                           if (netapp::post(Command::invite(tag))) note("Invitation", "Inviting " + shown + ".");
                       },
                       [online] { return !online; });
                std::string room, listing;
                for (const auto& i : mSnap.invites)
                    if (i.tag == tag) room = i.room;
                for (const auto& l : mSnap.listings)
                    if (l.tag == tag && l.free > 0) listing = l.id;
                if (!room.empty() || !listing.empty())
                    action(pane, "online-act-join", "Join their game", [room, listing] {
                        netapp::post(room.empty() ? Command::join_listing(listing) : Command::accept_invite(room));
                    });
                action(pane, "online-act-hide", "Appear offline to them", [tag, shown] {
                    if (netapp::post(Command::hide(tag, true)))
                        note("Appear offline", "You now appear offline to " + shown + ".");
                });
                action(pane, "online-act-show", "Appear online to them again", [tag, shown] {
                    if (netapp::post(Command::hide(tag, false)))
                        note("Appear online", "Your status is shown to " + shown + " again.");
                });
                action(pane, "online-act-remove", "Remove friend", [this, tag, shown] {
                    confirm("Remove friend", "Remove " + shown + " from your friends?", "Remove", "online-remove-yes",
                            [tag] { netapp::post(Command::friend_remove(tag)); }, true);
                });
                action(pane, "online-act-block", "Block", [this, tag, shown] {
                    confirm("Block", "Block " + shown + "? They cannot ask you again or join your games.", "Block",
                            "online-block-yes", [tag] { netapp::post(Command::friend_block(tag)); }, true);
                });
                report_buttons(pane, "Report " + shown, [tag](int r) { return Command::report_tag(tag, r); });
            });
    }
    n = 0;
    for (const std::string& tag : mSnap.outgoing_requests) {
        const std::string shown = clean_text(tag, kTagChars);
        row(p, "online-asked-friend-" + std::to_string(n++), "asked:" + tag, shown,
            [] { return Rml::String("Asked"); }, [this, tag, shown](Pane& pane) {
                pane.add_text("Waiting for " + shown + " to answer.");
                action(pane, "online-act-withdraw", "Withdraw the request",
                       [tag] { netapp::post(Command::friend_remove(tag)); });
            });
    }
    text_row(p, "online-unblock", "Unblock a player", [] { return Rml::String("Name#1234"); },
             [](std::string v) {
                 if (v.empty() || v == "Name#1234") return;
                 if (!netui::valid_tag_input(v)) return note("Unblock", "Type the whole tag, like Riolu#1234.");
                 if (netapp::post(Command::friend_unblock(v))) note("Unblock", "Unblocking " + clean_text(v, kTagChars) + ".");
             },
             "Type the tag of a player you blocked.", 45);
    button_row(p, "online-friends-refresh", "Refresh", [](Pane& pane) { pane.add_text("Asks the server again."); },
               [] { netapp::post(Command::refresh_friends()); });
}

// Asks the server for the open games; when that cannot be done now, update() does it once it can.
void OnlineWindow::ask_listings() {
    mListingsFrom = netapp::post(Command::refresh_listings()) ? netapp::service().get() : nullptr;
}

void OnlineWindow::build_find(Rml::Element* content) {
    Panes p = open_page(content, Page::Find, "online-find");
    if (needs_account(p)) return;
    button_row(p, "online-refresh", "Refresh the list", [](Pane& pane) { pane.add_text("Asks the server for open games."); },
               [this] { ask_listings(); });
    int n = 0;
    for (const auto& join : mSnap.outgoing_joins) {
        auto* e = p.left.add_text(join.state == skyonline::OutgoingJoin::State::Waiting ? "Asked to join: waiting for the host."
                                                                                       : "A host said no to your request.");
        e->SetId(n++ ? "" : "online-asked");
        e->SetClass("online-note", true);
    }
    p.left.add_section("Open games");
    if (mSnap.listings.empty())
        p.left.add_text(mSnap.listings_loaded ? "No open games right now." : "Looking for games...")->SetClass("online-note", true);
    const std::string build = netapp::build_id(), rom = netapp::rom_id();
    n = 0;
    for (const auto& l : mSnap.listings) {
        const bool other_version = l.build != build || (!rom.empty() && l.rom != rom);
        const std::string value = (l.friend_ ? "Friend, " : "") + (other_version ? std::string("other version") : free_text(l.free));
        auto& entry = row(p, "online-listing-" + std::to_string(n++), "listing:" + l.id, netui::preset_title(l.preset),
            [value] { return Rml::String(value); }, [this, l, other_version](Pane& pane) {
                pane.add_text(netui::preset_title(l.preset))->SetClass("online-title", true);
                pane.add_text(std::string("Host: ") + (l.tag ? clean_text(*l.tag, kTagChars) : std::string("not shown")) +
                              (l.friend_ ? " (friend)" : ""));
                pane.add_text("Tags: " + tags_text(l.tags));
                pane.add_text("Place: " + place_text(l.place) + ". " + free_text(l.free) + " of " + std::to_string(l.slots) + ".");
                if (other_version)
                    pane.add_text("This game runs another SkyPC version or ROM: playing together needs the same ones.")
                        ->SetClass("online-warning", true);
                const std::string id = l.id;
                const bool full = l.free <= 0;
                action(pane, "online-act-join", "Ask to join", [id] { netapp::post(Command::join_listing(id)); },
                       [full, other_version] { return full || other_version; });
                report_buttons(pane, "Report this game", [id](int r) { return Command::report_listing(id, r); });
            });
        entry.root()->SetAttribute("listing", l.id);
    }
}

int OnlineWindow::places() { return cfg().coop_seamless ? sSlots : std::clamp(cfg().coop_players, 2, 4) - 1; }

void OnlineWindow::open_game() {
    skyonline::ListingSpec spec;
    spec.preset = sPreset;
    spec.tags.assign(sTags.begin(), sTags.end());
    spec.slots = places();
    spec.build = netapp::build_id();
    spec.rom = netapp::rom_id();
    spec.show_tag = sShowTag;
    spec.friends_only = sFriendsOnly || cfg().net_join_policy == NetJoinPolicy::Friends;
    netapp::post(Command::publish_listing(std::move(spec)));
}

void OnlineWindow::build_game(Rml::Element* content) {
    Panes p = open_page(content, Page::Game, "online-game");
    if (needs_account(p)) return;
    if (mSnap.muted_until_ms)
        p.left.add_text("Reports from other players: strangers cannot see your public games for now. Friends still can.")
            ->SetClass("online-warning", true);

    const std::vector<netapp::Member> members = netapp::members();
    // (slot 0 is the host: when it is among the others, the player is a guest, and leaves instead of removing)
    const bool guest = std::any_of(members.begin(), members.end(), [](const netapp::Member& m) { return m.slot == 0; });
    const bool listed = !mSnap.own_listing_id.empty();
    if (listed) build_listing_rows(p);
    else if (guest) p.left.add_text("You are in someone's game: leave it before opening your own.")->SetClass("online-note", true);
    else build_open_rows(p);
    // Who is in the game can be left or removed whatever the listing says: a guest has none, nor does a room made for an
    // invitation.
    if (listed || !members.empty()) build_members(p, members);
}

void OnlineWindow::build_open_rows(Panes& p) {
    row(p, "online-preset", "preset", "Title", [] { return Rml::String(netui::preset_title(sPreset)); },
        [](Pane& pane) {
            for (int i = 0; i < int(netui::kPresets.size()); i++)
                pane.add_button({.text = netui::preset_title(i), .isSelected = [i] { return sPreset == i; }, .isDisabled = {}})
                    .on_pressed([i] { sPreset = i; })
                    .root()
                    ->SetId("online-preset-" + std::to_string(i));
        });
    row(p, "online-tags", "tags", "Tags",
        [] {
            return Rml::String(sTags.empty() ? std::string("None") : std::to_string(sTags.size()) + " of 3");
        },
        [](Pane& pane) {
            pane.add_text("Up to three.")->SetClass("online-note", true);
            for (int i = 0; i < int(netui::kTags.size()); i++)
                pane.add_button({.text = netui::tag_name(i), .isSelected = [i] { return sTags.count(i) > 0; }, .isDisabled = {}})
                    .on_pressed([i] {
                        if (!sTags.erase(i) && sTags.size() < skyonline::kMaxListingTags) sTags.insert(i);
                    })
                    .root()
                    ->SetId("online-tag-" + std::to_string(i));
        });
    row(p, "online-slots", "slots", "Places for others", [] { return Rml::String(std::to_string(places())); },
        [](Pane& pane) {
            if (!cfg().coop_seamless) {
                pane.add_text("A shared story waits for everyone: the places are the Players of the Co-op window, less you.");
                return;
            }
            for (int i = 1; i <= 3; i++)
                pane.add_button({.text = std::to_string(i), .isSelected = [i] { return sSlots == i; }, .isDisabled = {}})
                    .on_pressed([i] { sSlots = i; })
                    .root()
                    ->SetId("online-slots-" + std::to_string(i));
        });
    row(p, "online-visibility", "visibility", "Who sees it",
        [] {
            return Rml::String(sFriendsOnly || cfg().net_join_policy == NetJoinPolicy::Friends ? "Friends only" : "Everyone");
        },
        [this](Pane& pane) {
            const auto locked = [] { return cfg().net_join_policy == NetJoinPolicy::Friends; };
            action(pane, "online-visibility-friends", "Friends only", [] { sFriendsOnly = true; });
            action(pane, "online-visibility-public", "Everyone", [] { sFriendsOnly = false; }, locked);
            if (locked())
                pane.add_text("Your setting \"Who may ask to join\" is Friends, so only friends see your game.");
            else
                pane.add_text("A public game needs an account that is at least 30 minutes old.");
        });
    row(p, "online-showtag", "showtag", "Show my tag", [] { return Rml::String(sShowTag ? "On" : "Off"); },
        [this](Pane& pane) {
            pane.add_text("On: the list shows your tag as the host.");
            pane.add_text("Players you accept see your tag either way.")->SetClass("online-note", true);
            action(pane, "online-showtag-toggle", "Change", [] { sShowTag = !sShowTag; });
        })
        .on_pressed([] { sShowTag = !sShowTag; });
    const bool no_rom = netapp::rom_id().empty();
    const bool no_relay = !netapp::fake() && cfg().net_relay.empty();
    // A shared story takes players only from the start screen, before it is made.
    const bool story_runs = !cfg().coop_seamless && app().game_running && app().game_running();
    button_row(p, "online-open-game", "Open my game",
               [](Pane& pane) {
                   pane.add_text("Lists your game under Find a game. You choose who joins.");
                   // (the mode is the Co-op window's; nobody is promised a way into a running dungeon)
                   pane.add_text(cfg().coop_seamless
                                     ? "Seamless: the others visit your town. Into a dungeon they come only if you ask them as you set out."
                                     : "Story together: open it on the start screen; your game starts when someone joins.")
                       ->SetClass("online-note", true);
                   pane.add_text("Reports only mute, never ban.")->SetClass("online-note", true);
               },
               [this] { open_game(); }, [no_rom, no_relay, story_runs] { return no_rom || no_relay || story_runs; });
    if (story_runs)
        p.left.add_text("To play your story together, open your game on the start screen.")->SetClass("online-note", true);
    if (no_rom) p.left.add_text("Start the game once before opening it to others.")->SetClass("online-note", true);
    if (no_relay) p.left.add_text("Enter a relay address under Settings first.")->SetClass("online-note", true);
}

void OnlineWindow::build_listing_rows(Panes& p) {
    const std::string free = free_text(mSnap.own_listing_free), title = netui::preset_title(sPreset);
    row(p, "online-open-state", "open", "Your game is open", [free] { return Rml::String(free); },
        [title](Pane& pane) {
            pane.add_text(title)->SetClass("online-title", true);
            pane.add_text("Others find it under Find a game. It closes when you close it or quit.");
            pane.add_text("Reports only mute, never ban.")->SetClass("online-note", true);
        });
    button_row(p, "online-close-game", "Close my game", [](Pane& pane) { pane.add_text("Takes it off the list."); },
               [] { netapp::post(Command::remove_listing()); });

    p.left.add_section("Asking to join");
    if (mSnap.join_requests.empty()) p.left.add_text("Nobody is asking.")->SetClass("online-note", true);
    int n = 0;
    for (const auto& j : mSnap.join_requests) {
        const std::string id = j.id, tag = j.tag, shown = clean_text(j.tag, kTagChars);
        row(p, "online-joinreq-" + std::to_string(n++), "join:" + id, shown, [] { return Rml::String("Waiting"); },
            [this, id, tag, shown](Pane& pane) {
                pane.add_text(shown + " asks to join your game.");
                action(pane, "online-act-accept", "Accept", [id] { netapp::post(Command::answer_join(id, true)); });
                action(pane, "online-act-decline", "Decline", [id] { netapp::post(Command::answer_join(id, false)); });
                report_buttons(pane, "Report " + shown, [tag](int r) { return Command::report_tag(tag, r); });
            });
    }
}

void OnlineWindow::build_members(Panes& p, const std::vector<netapp::Member>& members) {
    p.left.add_section("Players");
    if (members.empty()) p.left.add_text("Nobody has joined yet.")->SetClass("online-note", true);
    const bool guest = std::any_of(members.begin(), members.end(), [](const netapp::Member& m) { return m.slot == 0; });
    int n = 0;
    for (const auto& m : members) {
        const int slot = m.slot;
        const std::string tag = m.tag, shown = m.tag.empty() ? "Player " + std::to_string(m.slot + 1) : clean_text(m.tag, kTagChars);
        row(p, "online-member-" + std::to_string(n++), "member:" + std::to_string(slot) + tag, shown,
            [] { return Rml::String("Playing"); }, [this, slot, tag, shown, guest](Pane& pane) {
                pane.add_text(guest ? "You are in a game with " + shown + "." : shown + " is in your game.");
                if (guest) action(pane, "online-act-leave", "Leave the game", [] { netapp::leave_room(); });
                else action(pane, "online-act-kick", "Remove from game", [slot] { netapp::kick(slot); });
                if (!tag.empty())
                    report_buttons(pane, "Report " + shown, [tag](int r) { return Command::report_tag(tag, r); });
            });
    }
}

void OnlineWindow::build_settings(Rml::Element* content) {
    Panes p = open_page(content, Page::Settings, "online-settings");
    const auto help = [](std::string text) { return [text](Pane& pane) { pane.add_text(text); }; };
    const auto toggle = [&](const std::string& id, const std::string& label, bool Settings::* field, const std::string& text) {
        const auto flip = [field] {
            cfg().*field = !(cfg().*field);
            save_cfg();
        };
        row(p, id, id, label, [field] { return Rml::String(cfg().*field ? "On" : "Off"); },
            [this, id, text, flip](Pane& pane) {
                pane.add_text(text);
                action(pane, id + "-change", "Change", flip);
            })
            .on_pressed(flip);
    };
    toggle("online-net-enabled", "Online play", &Settings::net_enabled,
           "Off by default. While on, the game talks to the server below: your status, friends and games.");
    const auto address = [&](const std::string& id, const std::string& label, const char* key, std::string Settings::* field,
                             const std::string& text, const std::string& wrong) {
        text_row(p, id, label, [field] { return Rml::String(cfg().*field); },
                 [key, field, wrong](std::string v) {
                     if (v == cfg().*field) return;
                     if (!set_setting(cfg(), key, v)) return note("Settings", wrong);
                     save_cfg();
                 },
                 text, 200);
    };
    address("online-net-server", "Server address", "net.server", &Settings::net_server,
            "The online server, for example https://online.example.org. https is required (plain http only for this "
            "computer).",
            "That is not a server address: use https://host or https://host:port.");
    address("online-net-audience", "Signing name", "net.audience", &Settings::net_audience,
            "Only if the server's operator says so. Empty: the host name of the server address.", "That is not a host name.");
    address("online-net-relay", "Relay address", "net.relay", &Settings::net_relay,
            "host:port of the server's relay, which carries the game between players.", "Use host:port.");

    static const char* const kPolicies[] = {"Friends", "Anyone", "Ask each time"};
    row(p, "online-net-policy", "policy", "Who may ask to join",
        [] { return Rml::String(kPolicies[std::clamp(int(cfg().net_join_policy), 0, 2)]); }, [](Pane& pane) {
            for (int i = 0; i < 3; i++)
                pane.add_button({.text = kPolicies[i], .isSelected = [i] { return int(cfg().net_join_policy) == i; }, .isDisabled = {}})
                    .on_pressed([i] {
                        cfg().net_join_policy = NetJoinPolicy(i);
                        save_cfg();
                    })
                    .root()
                    ->SetId("online-net-policy-" + std::to_string(i));
            pane.add_text("Friends: only friends see your games. Anyone: your games can be public. Ask each time: public, and "
                          "every request waits for you.");
        });
    toggle("online-net-auto", "Accept automatically", &Settings::net_auto_accept,
           "Says yes to every join request that is allowed. Not used with \"Ask each time\".");
    toggle("online-net-offline", "Appear offline", &Settings::net_appear_offline,
           "Everybody sees you as offline.");
    if (mSnap.state == ServiceState::UpgradeRequired) return;  // (nothing more is sent to the server)
    button_row(p, "online-net-test", "Test connection",
               [help](Pane& pane) {
                   help("Asks the server address once whether a SkyPC server answers. The relay is used only in a game.")(pane);
                   auto* result = pane.add_text(netapp::connection_result());
                   result->SetId("online-test-result");
                   result->SetClass("online-title", true);
               },
               [] { netapp::test_connection(cfg()); });
}

// ---- rows and actions ----

SelectButton& OnlineWindow::row(Panes& p, const std::string& id, const std::string& key, const std::string& label,
                                std::function<Rml::String()> value, Detail detail, std::function<bool()> disabled) {
    auto& button = p.left.add_select_button({.key = label, .getValue = std::move(value), .isDisabled = std::move(disabled)});
    button.root()->SetId(id);
    button.root()->SetClass("plain", true);
    mRows.push_back({key, id, &button});
    p.left.register_control(button, p.right, [this, key, detail = std::move(detail)](Pane& pane) {
        mSelected = key;
        if (detail) detail(pane);
    });
    return button;
}

void OnlineWindow::text_row(Panes& p, const std::string& id, const std::string& label, std::function<Rml::String()> value,
                            std::function<void(std::string)> commit, const std::string& help, int max) {
    auto& button = p.left.add_child<StringButton>(StringButton::Props{
        .key = label,
        .getValue = std::move(value),
        .setValue = [commit = std::move(commit)](Rml::String v) { commit(trimmed(std::move(v))); },
        .maxLength = max,
    });
    button.root()->SetId(id);
    button.root()->SetClass("plain", true);
    mRows.push_back({id, id, &button});
    p.left.register_control(button, p.right, [this, id, help](Pane& pane) {
        mSelected = id;
        pane.add_text(help);
    });
}

Button& OnlineWindow::action(Pane& pane, const std::string& id, const std::string& label, std::function<void()> fn,
                             std::function<bool()> disabled) {
    auto& button = pane.add_button(ControlledButton::Props{.text = label, .isDisabled = std::move(disabled)});
    button.root()->SetId(id);
    button.on_pressed([fn = std::move(fn)] {
        play_sound(kSoundItemChange);
        fn();
    });
    button.update();
    return button;
}

Button& OnlineWindow::button_row(Panes& p, const std::string& id, const std::string& label, Detail detail,
                                 std::function<void()> fn, std::function<bool()> disabled) {
    auto& button = action(p.left, id, label, std::move(fn), std::move(disabled));
    mRows.push_back({id, id, &button});
    p.left.register_control(button, p.right, [this, id, detail = std::move(detail)](Pane& pane) {
        mSelected = id;
        if (detail) detail(pane);
    });
    return button;
}

void OnlineWindow::report_buttons(Pane& pane, const std::string& heading, std::function<Command(int)> command) {
    pane.add_text(heading)->SetClass("online-title", true);
    pane.add_text("Reports only mute, never ban.")->SetClass("online-note", true);
    for (const auto& reason : netui::kReasons) {
        const int code = reason.code;
        action(pane, "online-report-" + std::to_string(code), std::string(reason.label), [command, code] {
            if (netapp::post(command(code))) note("Report", "Sending your report. Reports only mute, never ban.");
        });
    }
}

void OnlineWindow::confirm(const std::string& title, const std::string& body, const std::string& yes, const std::string& id,
                           std::function<void()> fn, bool danger) {
    push(std::make_unique<Modal>(Modal::Props{
        .title = title,
        .bodyText = body,
        .actions =
            {
                ModalAction{.label = "Cancel", .onPressed = [](Modal& m) { m.pop(); }, .id = "online-modal-cancel"},
                ModalAction{.label = yes,
                            .onPressed =
                                [fn = std::move(fn)](Modal& m) {
                                    m.pop();
                                    fn();
                                },
                            .id = id},
            },
        .onDismiss = [](Modal& m) { m.pop(); },
        .variant = danger ? "danger" : "",
    }));
}

// ---- the recovery key ----

// Only ever on the player's own request. The text is not logged and not kept.
void OnlineWindow::show_recovery() {
    std::string error;
    const auto text = netapp::export_recovery(error);
    if (!text) return note("Recovery key", clean_text(error, kMessageChars));
    auto modal = std::make_unique<Modal>(Modal::Props{
        .title = "Recovery key",
        .bodyText = "Keep this private: it is your account. Store it somewhere safe.",
        .actions =
            {
                ModalAction{.label = "Copy",
                            .onPressed =
                                [text = *text](Modal&) {
                                    if (SDL_SetClipboardText(text.c_str()))
                                        note("Recovery key", "Copied. Other programs can read the clipboard: clear it afterwards.");
                                },
                            .id = "online-recovery-copy"},
                ModalAction{.label = "Close", .onPressed = [](Modal& m) { m.pop(); }, .id = "online-modal-close"},
            },
        .onDismiss = [](Modal& m) { m.pop(); },
    });
    auto* shown = modal->content_pane().add_rml(escape_lines(*text));
    shown->SetId("online-recovery-text");
    shown->SetClass("online-code", true);
    push(std::move(modal));
}

void OnlineWindow::confirm_recovery() {
    confirm("Recovery key",
            "The recovery key IS your account: whoever reads it can use it. Do not show it on a stream, in a screenshot or "
            "to anyone.",
            "Show key", "online-recovery-reveal", [this] { show_recovery(); });
}

void OnlineWindow::forget_account() {
    push(std::make_unique<Modal>(Modal::Props{
        .title = "Forget this account",
        .bodyText = "The server does not accept this account. This can also be a wrong Server address or Signing name: check "
                    "Settings first. The key is not deleted: it is set aside in the data folder (online_key.bin.forgotten-...). "
                    "Forgetting it does not lift a ban.",
        .actions =
            {
                ModalAction{.label = "Cancel", .onPressed = [](Modal& m) { m.pop(); }, .id = "online-modal-cancel"},
                ModalAction{.label = "Show recovery key",
                            .onPressed =
                                [this](Modal& m) {
                                    m.pop();
                                    confirm_recovery();
                                },
                            .id = "online-forget-recovery"},
                ModalAction{.label = "Forget",
                            .onPressed =
                                [](Modal& m) {
                                    m.pop();
                                    netapp::post(Command::forget_account());
                                },
                            .id = "online-forget-yes"},
            },
        .onDismiss = [](Modal& m) { m.pop(); },
        .variant = "danger",
    }));
}

// Right after the account was made: the key is all there is of it.
void OnlineWindow::offer_backup() {
    push(std::make_unique<Modal>(Modal::Props{
        .title = "Save your recovery key",
        .bodyText = "The key on this computer is the only way into this account: there is no password and no e-mail. Lose "
                    "it and the account is gone. Save the recovery key somewhere safe.",
        .actions =
            {
                ModalAction{.label = "Later", .onPressed = [](Modal& m) { m.pop(); }, .id = "online-backup-later"},
                ModalAction{.label = "Show recovery key",
                            .onPressed =
                                [this](Modal& m) {
                                    m.pop();
                                    show_recovery();
                                },
                            .id = "online-backup-show"},
            },
        .onDismiss = [](Modal& m) { m.pop(); },
    }));
}

void OnlineWindow::import_from(bool clipboard) {
    sOfferBackup = false;  // (an imported key has been saved already)
    confirm("Import account",
            "The account on this computer is replaced by the imported one. Save its recovery key first if you still need it.",
            "Import", "online-import-yes", [clipboard] {
                if (clipboard) {
                    char* raw = SDL_GetClipboardText();
                    std::string text = raw ? raw : "";
                    SDL_free(raw);
                    if (text.empty() || text.size() > kRecoveryBytes) return note("Import", "No recovery key in the clipboard.");
                    netapp::import_recovery(std::move(text));
                } else {
                    open_file_dialog({{"Text", "txt"}, {"All files", "*"}}, [](const std::string& path) {
                        skyonline::Bytes data;
                        const std::u8string u8(path.begin(), path.end());
                        if (!skyonline::read_file(std::filesystem::path(u8), data, kRecoveryBytes))
                            return note("Import", "That file cannot be read, or is not a recovery key.");
                        netapp::import_recovery(std::string(data.begin(), data.end()));
                    });
                }
            },
            true);
}

// ---- keeping up with the service ----

// What the pages are made of: when it changes, the open page is built again.
std::string OnlineWindow::signature(const Snapshot& s) const {
    std::string out;
    const auto add = [&out](const std::string& v) { out += v, out += '\x1f'; };
    const auto num = [&add](long long v) { add(std::to_string(v)); };
    num(int(s.state)), add(s.message), add(s.own_tag), add(s.last_error), add(s.pins_error);
    num(s.pins_reset), num(s.account_rejected), num(s.listings_loaded), num(s.muted_until_ms.has_value());
    add(s.own_listing_id), num(s.own_listing_free);
    for (const auto& f : s.friends) add(f.tag), add(f.status), num(f.dungeon.value_or(-1));
    add("|");
    for (const auto& t : s.incoming_requests) add(t);
    add("|");
    for (const auto& t : s.outgoing_requests) add(t);
    add("|");
    for (const auto& i : s.invites) add(i.room), add(i.tag);
    add("|");
    for (const auto& l : s.listings) add(l.id), num(l.free), num(l.preset), num(l.friend_), num(l.place), add(l.tag.value_or(""));
    add("|");
    for (const auto& j : s.join_requests) add(j.id), add(j.tag);
    add("|");
    for (const auto& j : s.outgoing_joins) add(j.pending_id), num(int(j.state));
    add("|");
    for (const auto& p : s.pin_changed) add(p.tag), add(p.new_fingerprint);
    add("|");
    for (const auto& m : netapp::members()) num(m.slot), add(m.tag);
    num(netapp::rom_id().empty());
    num(netapp::has_account_key()), num(cfg().net_relay.empty());
    return out;
}

Rml::Element* OnlineWindow::element(const std::string& id) const { return id.empty() ? nullptr : mDocument->GetElementById(id); }

bool OnlineWindow::editing() const {
    const auto* focused = mDocument->GetContext()->GetFocusElement();
    return focused != nullptr && focused->GetTagName() == "input";
}

void OnlineWindow::rebuild() {
    auto* context = mDocument->GetContext();
    std::string focused_id;
    bool inside = false;
    for (auto* e = context->GetFocusElement(); e != nullptr; e = e->GetParentNode()) {
        if (focused_id.empty()) focused_id = e->GetId();
        if (e == mContentRoot) inside = true;
    }
    std::string focused_key;  // set when the focus is on a list row
    for (const Row& r : mRows)
        if (r.id == focused_id) focused_key = r.key;
    const std::string selected = mSelected;
    const bool was = std::exchange(mRebuilding, true);
    bool pinned = false;  // the chosen row stays chosen while the mouse passes over others
    for (const Row& r : mRows)
        if (r.key == selected) pinned = r.component->selected();
    refresh_active_tab();
    mRebuilding = was;
    if (!inside) return;
    const auto find = [this](const std::string& key) -> Rml::Element* {
        for (const Row& r : mRows)
            if (r.key == key) return element(r.id);
        return nullptr;
    };
    auto* chosen = find(selected);
    if (chosen) chosen->Focus(true);  // (fills the right pane again)
    Rml::Element* target = !focused_key.empty() ? find(focused_key) : chosen ? element(focused_id) : nullptr;
    if (target && target != chosen) target->Focus(true);
    else if (!target && !chosen) Window::focus();
    if (pinned)
        for (const Row& r : mRows)
            if (r.key == selected) r.component->set_selected(true);
}

// Texts that change without the page changing.
void OnlineWindow::live_text() {
    if (auto* result = element("online-test-result")) set_text_content(result, netapp::connection_result());
    if (netapp::fake())  // (for the UI tests: what was sent)
        for (const auto& [name, count] : netapp::fake_sent()) mRoot->SetAttribute("sent-" + name, std::to_string(count));
}

void OnlineWindow::update() {
    bool failed = false;
    if (const std::string notice = netapp::take_notice(&failed); !notice.empty())
        note("Online", clean_text(notice, kMessageChars), failed ? "warning" : "info");
    if (mShown == Page::Find) {
        const auto service = netapp::service();
        if (service && service.get() != mListingsFrom) ask_listings();
    }
    if (top_document() == this && !editing()) {
        const Snapshot now = fetch();
        if (signature(now) != mSignature) rebuild();
        if (sOfferBackup && !mSnap.own_tag.empty()) {
            sOfferBackup = false;
            offer_backup();
        }
    }
    live_text();
    Window::update();
}

}  // namespace

std::unique_ptr<Document> make_online_window() { return std::make_unique<OnlineWindow>(); }

}  // namespace ui
