// Adapted from Dusklight (CC0), src/dusk/ui/achievements.cpp: F1 > Achievements.
#include "achievements_window.hpp"

#include "nav_types.hpp"
#include "pane.hpp"
#include "sound.hpp"

#include <algorithm>
#include <format>
#include <memory>

namespace ui {
namespace {

struct CategoryInfo {
    const char* key;
    const char* label;
};

constexpr CategoryInfo kCategories[] = {
    {"story", "Story"},
    {"exploration", "Exploration"},
    {"team", "Team"},
    {"legends", "Legends"},
    {"postgame", "After the story"},
    {"glitched", "Glitched"},
};

void append_achievement_info(Rml::Element* parent, const eos::ach::Entry& e) {
    const eos::ach::Def& d = *e.def;
    auto* header = append(parent, "achievement-header");
    auto* name = append(header, "achievement-name");
    name->SetClass("unlocked", e.unlocked);
    append_text(name, d.title);
    auto* points = append(header, "achievement-points");
    append_text(points, std::format("{} pts", d.points));
    auto* badge = append(header, "status-badge");
    badge->SetClass(e.unlocked ? "success" : "error", true);
    append_text(badge, e.unlocked ? "Unlocked" : "Locked");

    auto* description = append(parent, "p");
    description->SetClass("achievement-desc", true);
    append_text(description, d.description + (d.type == "bonus" ? " (bonus)" : ""));
    if (d.counter()) {
        const float fraction = d.goal > 0 ? float(e.progress) / float(d.goal) : 1.0f;
        auto* progress = append(parent, "progress");
        progress->SetAttribute("value", fraction);
        progress->SetClass(e.unlocked ? "success" : "info", true);
        append_text(append(parent, "achievement-progress"), std::format("{} / {}", e.progress, d.goal));
    }
}

class AchievementRow : public FluentComponent<AchievementRow> {
public:
    AchievementRow(Rml::Element* parent, const eos::ach::Entry& e) : FluentComponent(create_row_root(parent)) {
        auto& btn = add_child<Button>(Button::Props{"×"});
        mClearButton = &btn;
        btn.root()->SetClassNames("achievement-clear compact danger");
        btn.root()->SetId("clear-" + e.def->key);
        btn.on_nav_command([this, key = e.def->key](Rml::Event&, NavCommand cmd) {
            if (cmd == NavCommand::Confirm) {
                if (mConfirming) {
                    play_sound(kSoundClick);
                    eos::ach::tracker().clear_one(key);
                    reset_confirm();
                } else {
                    mConfirming = true;
                    mClearButton->set_text("Clear?");
                }
                return true;
            }
            if (cmd == NavCommand::Cancel && mConfirming) {
                reset_confirm();
                return true;
            }
            return false;
        });
        Component::listen(btn.root(), Rml::EventId::Blur, [this](Rml::Event&) { reset_confirm(); });
        append_achievement_info(append(mRoot, "achievement-info"), e);
    }

    bool focus() override { return mClearButton->focus(); }

private:
    static Rml::Element* create_row_root(Rml::Element* parent) {
        return parent->AppendChild(parent->GetOwnerDocument()->CreateElement("achievement-row"));
    }
    void reset_confirm() {
        mConfirming = false;
        mClearButton->set_text("×");
    }

    Button* mClearButton = nullptr;
    bool mConfirming = false;
};

}  // namespace

AchievementsWindow::AchievementsWindow() {
    mTotalEl = mRoot->AppendChild(mDocument->CreateElement("achievement-total"));
    update_total();
    mSnapshot = eos::ach::tracker().entries();

    for (const auto& cat : kCategories) {
        const auto all = eos::ach::tracker().entries();
        if (std::none_of(all.begin(), all.end(), [&](const auto& e) { return e.def->category == cat.key; })) continue;
        add_tab(cat.label, [this, key = std::string(cat.key)](Rml::Element* content) {
            const auto entries = eos::ach::tracker().entries();
            int total = 0, unlocked = 0;
            for (const auto& e : entries)
                if (e.def->category == key) ++total, unlocked += e.unlocked;

            auto& pane = add_child<Pane>(content, Pane::Type::Controlled);
            pane.add_section(std::format("{} / {} unlocked", unlocked, total));
            for (const auto& e : entries)
                if (e.def->category == key) pane.add_child<AchievementRow>(e);

            pane.add_section("Actions");
            auto& clear_all = pane.add_button("Clear all achievements");
            clear_all.root()->SetClass("danger", true);
            auto* clear_ptr = &clear_all;
            auto confirming = std::make_shared<bool>(false);
            clear_all.on_nav_command([clear_ptr, confirming](Rml::Event&, NavCommand cmd) {
                if (cmd == NavCommand::Confirm) {
                    if (*confirming) {
                        play_sound(kSoundClick);
                        eos::ach::tracker().clear_all();
                        *confirming = false;
                        clear_ptr->set_text("Clear all achievements");
                    } else {
                        *confirming = true;
                        clear_ptr->set_text("Are you sure? They unlock again while you play.");
                    }
                    return true;
                }
                if (cmd == NavCommand::Cancel && *confirming) {
                    *confirming = false;
                    clear_ptr->set_text("Clear all achievements");
                    return true;
                }
                return false;
            });
            clear_all.listen(Rml::EventId::Blur, [clear_ptr, confirming](Rml::Event&) {
                *confirming = false;
                clear_ptr->set_text("Clear all achievements");
            });
        });
    }
}

void AchievementsWindow::update() {
    const auto current = eos::ach::tracker().entries();
    bool dirty = current.size() != mSnapshot.size();
    for (size_t i = 0; !dirty && i < current.size(); ++i)
        dirty = current[i].progress != mSnapshot[i].progress || current[i].unlocked != mSnapshot[i].unlocked;
    if (dirty) {
        mSnapshot = current;
        refresh_active_tab();
        update_total();
    }
    Window::update();
}

void AchievementsWindow::update_total() {
    if (!mTotalEl) return;
    const auto all = eos::ach::tracker().entries();
    int unlocked = 0, points = 0, total_points = 0;
    for (const auto& e : all) {
        total_points += e.def->points;
        if (e.unlocked) ++unlocked, points += e.def->points;
    }
    set_text_content(mTotalEl, std::format("{} / {}  ·  {} / {} pts", unlocked, all.size(), points, total_points));
}

}  // namespace ui
