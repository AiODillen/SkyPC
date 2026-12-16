// Adapted from Dusklight (CC0), src/dusk/ui/menu_bar.cpp
#include <vector>
#include <fstream>
#include <filesystem>
#include <algorithm>
#include "menu_bar.hpp"

#include "achievements_window.hpp"
#include "app.hpp"
#include "host.hpp"
#include "modal.hpp"
#include "online_window.hpp"
#include "settings_window.hpp"
#include "ui.hpp"
#include "window.hpp"

#include <RmlUi/Core.h>

#include <cmath>

namespace ui {
namespace {

const Rml::String kDocumentSource = R"RML(
<rml>
<head>
    <link type="text/rcss" href="res/rml/theme.rcss" />
    <link type="text/rcss" href="res/rml/controls.rcss" />
    <link type="text/rcss" href="res/rml/tabbing.rcss" />
    <link type="text/rcss" href="res/rml/popup.rcss" />
</head>
<body>
    <popup id="popup" />
</body>
</rml>
)RML";

bool sQuitConfirmOpen = false;

}  // namespace

// The Quit tab, the window's close button and the start screen's Quit all ask the same question.
void request_quit_confirm() {
    if (sQuitConfirmOpen) {
        return;
    }
    sQuitConfirmOpen = true;
    const auto dismiss = [](Modal& modal) {
        sQuitConfirmOpen = false;
        modal.pop();
    };
    push_document(std::make_unique<Modal>(Modal::Props{
        .title = "Quit",
        .bodyText = "Unsaved progress will be lost.",
        .actions =
            {
                ModalAction{
                    .label = "Cancel",
                    .onPressed =
                        [dismiss](Modal& modal) {
                            play_sound(kSoundWindowClose);
                            dismiss(modal);
                        },
                },
                ModalAction{
                    .label = "Quit",
                    .onPressed =
                        [dismiss](Modal& modal) {
                            play_sound(kSoundClick);
                            dismiss(modal);
                            if (app().quit) {
                                app().quit();
                            }
                        },
                },
            },
        .onDismiss = dismiss,
        .icon = "question-mark",
    }));
}

MenuBar::MenuBar()
    : Document(kDocumentSource, false, DocumentScope::MenuBar),
      mRoot(mDocument->GetElementById("popup")) {
    mTabBar = std::make_unique<TabBar>(mRoot, TabBar::Props{
                                                  .onClose =
                                                      [this] {
                                                          play_sound(kSoundMenuClose);
                                                          hide(false);
                                                      },
                                                  .autoSelect = false,
                                              });

    // Hide document after transition completion
    listen(mRoot, Rml::EventId::Transitionend, [this](Rml::Event& event) {
        if (event.GetTargetElement() == mRoot && !mRoot->HasAttribute("open") &&
            Document::visible())
        {
            Document::hide(mPendingClose);
        }
    });

    build_tabs();
}

namespace {
// The newest bug dumps under the data folder's reports/ (folders bug-<date>-<time>-<frame> with a state.sky), newest first: a label
// "2026-11-03 14:02 · frame 45460 · <first line of the description>" and the checkpoint path.
struct LocalDump { std::string label; std::filesystem::path state; };
std::vector<LocalDump> local_dumps() {
    std::vector<LocalDump> out;
    if (app().data_dir.empty()) return out;
    std::error_code ec;
    std::vector<std::filesystem::path> dirs;
    for (const auto& e : std::filesystem::directory_iterator(app().data_dir / "reports", ec))
        if (e.is_directory(ec) && e.path().filename().string().rfind("bug-", 0) == 0 && std::filesystem::exists(e.path() / "state.sky", ec))
            dirs.push_back(e.path());
    std::sort(dirs.begin(), dirs.end(), [](const auto& a, const auto& b) { return a.filename() > b.filename(); });
    if (dirs.size() > 8) dirs.resize(8);
    for (const auto& d : dirs) {
        const std::string n = d.filename().string();  // bug-YYYYMMDD-HHMMSS-frame
        std::string label = n;
        if (n.size() > 20 && n[12] == '-' && n[19] == '-')
            label = n.substr(4, 4) + "-" + n.substr(8, 2) + "-" + n.substr(10, 2) + " " + n.substr(13, 2) + ":" + n.substr(15, 2) + " \u00b7 frame " + n.substr(20);
        std::ifstream f(d / "description.txt");
        std::string line;
        if (f && std::getline(f, line) && !line.empty()) label += " \u00b7 " + (line.size() > 48 ? line.substr(0, 47) + "\u2026" : line);
        out.push_back({label, d / "state.sky"});
    }
    return out;
}
}  // namespace

void MenuBar::build_tabs() {
    mTabBar->add_tab("Settings", [this] { push(std::make_unique<SettingsWindow>()); }).root()->SetId("open-settings");
    mTabBar->add_tab("Achievements", [this] { push(std::make_unique<AchievementsWindow>()); }).root()->SetId("open-achievements");
    mTabBar->add_tab("Online", [this] { push(make_online_window()); }).root()->SetId("open-online");

    // Debug: native rendering vs the game's own, per part (testing the native replacements).
    mTabBar->add_tab("Debug", [this] { push(std::make_unique<DebugWindow>()); }).root()->SetId("open-debug");
    mTabBar->add_tab("Screenshot", [this] {
        mTabBar->set_active_tab(-1);
        if (!app().game_running || !app().game_running()) return;
        hide(false);
        if (app().screenshot) app().screenshot();
    }).root()->SetId("take-screenshot");
    mTabBar->add_tab("Bug dump", [this] {
        mTabBar->set_active_tab(-1);
        if (!app().game_running || !app().game_running()) return;
        auto modal = std::make_unique<Modal>(Modal::Props{
            .title = "Create bug report",
            .bodyText = "Describe what happened, what you expected and how to reproduce it. "
                        "Saves a screenshot, your description and a loadable checkpoint on this PC. "
                        "The checkpoint includes save and console profile data. Nothing is uploaded.",
            .actions = {
                ModalAction{.label = "Cancel", .onPressed = [](Modal& m) { m.pop(); }},
                ModalAction{.label = "Create bug dump", .onPressed = [this](Modal& m) {
                    auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(
                        m.content_pane().root()->QuerySelector("#bug-description"));
                    const std::string description = input ? input->GetValue() : "";
                    m.pop();
                    hide(false);
                    if (app().report_issue) app().report_issue(description);
                }},
            },
            .onDismiss = [](Modal& m) { m.pop(); },
        });
        auto* field = append(modal->content_pane().root(), "textarea");
        field->SetId("bug-description");
        field->SetAttribute("rows", "5");
        field->SetAttribute("maxlength", "16000");
        field->SetProperty("display", "block");
        field->SetProperty("width", "100%");
        field->SetProperty("height", "150dp");
        field->SetProperty("background-color", "#182333");
        field->SetProperty("color", "#ffffff");
        field->SetProperty("padding", "8dp");
        // Keep multiline editing keys in the textarea; Escape and Tab still navigate the dialog.
        modal->listen(field, Rml::EventId::Keydown, [](Rml::Event& e) {
            const int key = e.GetParameter<int>("key_identifier", 0);
            if (key != Rml::Input::KI_ESCAPE && key != Rml::Input::KI_TAB) e.StopPropagation();
        });
        push(std::move(modal));
    }).root()->SetId("bug-dump");
    // Load dump (only with reports on this PC): the newest local bug dumps; picking one starts the program again at its checkpoint.
    if (!local_dumps().empty()) mTabBar->add_tab("Load dump", [this] {
        mTabBar->set_active_tab(-1);
        std::vector<ModalAction> actions;
        for (const auto& d : local_dumps()) {
            actions.push_back(ModalAction{.label = d.label, .onPressed = [this, state = d.state](Modal& m) {
                m.pop();
                hide(false);
                if (app().load_bug_dump) app().load_bug_dump(state);
            }});
        }
        actions.push_back(ModalAction{.label = "Cancel", .onPressed = [](Modal& m) { m.pop(); }});
        push(std::make_unique<Modal>(Modal::Props{
            .title = "Load bug dump",
            .bodyText = "The game starts again and replays the dump to its checkpoint, then pauses there. "
                        "Progress since your last save is lost.",
            .actions = std::move(actions),
            .onDismiss = [](Modal& m) { m.pop(); },
            .isVertical = true,
        }));
    }).root()->SetId("load-dump");
    mTabBar->add_tab("Quit", [this] {
        mTabBar->set_active_tab(-1);
        request_quit_confirm();
    });
}

void MenuBar::show() {
    Document::show();
    mRoot->SetAttribute("open", "");
    mTabBar->set_active_tab(-1);
    if (!mTabBar->focus_tab(mFocusedTabTitle)) {
        mTabBar->focus();
    }
}

void MenuBar::hide(bool close) {
    mFocusedTabTitle = mTabBar->focused_tab_title();
    mRoot->RemoveAttribute("open");
    if (close) {
        mPendingClose = true;
    }
    if (!host::animations_enabled()) {
        // No transition will end (tests turn them off): hide right away.
        Document::hide(close);
    }
}

void MenuBar::update() {
    update_safe_area();
    Document::update();
}

void MenuBar::update_safe_area() noexcept {
    if (mDocument == nullptr || mTabBar == nullptr) {
        return;
    }

    Rml::Context* context = mDocument->GetContext();
    Insets safeInsets = safe_area_insets(context);
    safeInsets = {
        0.0f,
        std::round(safeInsets.right),
        0.0f,
        std::round(safeInsets.left),
    };
    if (safeInsets == mTabBarPadding) {
        return;
    }

    mTabBarPadding = safeInsets;
    auto* tabBar = mTabBar->root();
    tabBar->SetProperty(
        Rml::PropertyId::PaddingRight, Rml::Property(safeInsets.right, Rml::Unit::PX));
    tabBar->SetProperty(
        Rml::PropertyId::PaddingLeft, Rml::Property(safeInsets.left, Rml::Unit::PX));
    if (auto* close = tabBar->QuerySelector("close")) {
        close->SetProperty(Rml::PropertyId::Right,
            Rml::Property(safeInsets.right + 8.0f * context->GetDensityIndependentPixelRatio(),
                Rml::Unit::PX));
    }
}

bool MenuBar::visible() const {
    return mRoot->HasAttribute("open");
}

bool MenuBar::handle_nav_command(Rml::Event& event, NavCommand cmd) {
    if (app().settings != nullptr && preset_pending(*app().settings)) {
        return true;
    }
    if (cmd == NavCommand::Cancel && visible()) {
        play_sound(kSoundMenuClose);
        hide(false);
        return true;
    }
    return Document::handle_nav_command(event, cmd);
}

bool MenuBar::focus() {
    return mTabBar->focus();
}

void MenuBar::refresh_tabs() {
    auto* menuBar = static_cast<MenuBar*>(find_document(DocumentScope::MenuBar));
    if (menuBar == nullptr) {
        return;
    }
    const auto focusedTitle = menuBar->mTabBar->focused_tab_title();
    if (!focusedTitle.empty()) {
        menuBar->mFocusedTabTitle = focusedTitle;
    }
    menuBar->mTabBar->clear_tabs();
    menuBar->build_tabs();
    if (menuBar->visible() && !menuBar->mTabBar->focus_tab(menuBar->mFocusedTabTitle)) {
        menuBar->mTabBar->focus();
    }
}

}  // namespace ui
