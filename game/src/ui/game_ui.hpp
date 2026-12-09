#pragma once
#include "document.hpp"
#include "../native_ui_model.hpp"
#include <map>
#include <optional>
namespace ui::game_ui {
using namespace eos::native_ui;
void publish(std::shared_ptr<const Snapshot> snapshot);
void set_diagnostic(bool shown); // the N1 observer panel (window list, row buttons): shadow mode only
// Shadow mode: where the original two-row menu sits in host pixels (window px). The native copy is drawn beside it, so the
// original stays visible for comparison. Supported mode places it where the original was; the original is suppressed (native_ui_bridge claimed_window) and the guest still
// owns input. `valid` false (or mode off) hides the native panel.
// `outside` (text panels drawn from a journal): the style's frame goes around the box, so the box itself holds the DS window's
// content; otherwise it takes its width from the content, which a small box at a large menu size cannot spare (job lists).
// `slim`: a talk box kSlimTalk as high as usual with the usual text size (over stacked screens; three lines still fit).
constexpr float kSlimTalk = 0.85f;
// `ds` (talk box): text scale when it does not follow the box height.
struct Placement { bool valid = false; float x = 0, y = 0, w = 0, h = 0, pad = 0; bool outside = false, slim = false; float ds = 0; };
struct PortraitView { bool valid = false; Placement place; eos::PortraitKey key; bool cutin = false; /* beside the talk box */ };
void set_portrait(const PortraitView& view);
void set_moves_placement(const Placement& placement); // the coloured moves panel (supported mode)
void set_alert_placement(const Placement& placement); // the dungeon alert box / battle log (supported mode)
// Boxes of the other DS screen drawn beside a list in single-screen play (the job lists' Job Summary, the Recycle Shop's name,
// Trade Requirement and Info: Snapshot::job_summary / side_boxes), each as a text box in the game's layout with that screen's
// palette. No window = hidden. `window` keeps its snapshot alive.
constexpr int kSideBoxes = 3;
struct SideBox { Placement place; std::shared_ptr<const Window> window; std::array<uint16_t,256> palette{}; };
// `panel` (valid): one frame around them all; the boxes are then drawn bare, on it.
void set_side_boxes(const std::array<SideBox,kSideBoxes>& boxes, const Placement& panel);
void set_side_portrait(const PortraitView& view); // the portrait that belongs to those boxes (the team member's summary)
void set_collection_placement(const Placement& placement); // the collection menu: shop goods, storage lists (supported mode)
void set_rich_menu_placements(const std::array<Placement, eos::native_ui::kRichPanels>& placements); // Snapshot::rich_menus, in the game's layout
void set_advanced_placement(const Placement& placement);
void set_item_info(const Placement& placement, const std::string& html); // the item details panel (item_info.hpp); invalid = hidden; pad = font px // the advanced menu (Snapshot::advanced), in the game's layout
void set_menu_style(int style); // Settings > Interface > Menu style (MenuStyle; body class ms-classic/-soft/-cards/-rim/-glass)
void set_smooth_font(bool smooth); // Settings > Interface > Game text = Smooth (body class `smooth`)
void set_backdrop(bool shown); // the dimmed picture behind menus in columns (main.cpp, menu_layout.hpp)
void set_placement(const Placement& placement,const Placement& dialogue = {}, const Placement& list = {}, const std::vector<Placement>& text = {});
std::optional<Action> take_action();
void clear_actions();
// Claims only the diagnostic panel; ordinary game mouse/touch elsewhere is untouched.
bool pointer(const SDL_Event& event, float pixel_ratio);
bool pointer_captured();
void release_pointer();
class Diagnostic : public Document {
public:
    Diagnostic();
    void show() override;
    void update() override;
protected:
    bool handle_nav_command(Rml::Event&, NavCommand) override { return false; }
private:
    std::shared_ptr<const Snapshot> shown_;
    Rml::Element *list_ = nullptr, *list_title_ = nullptr, *list_rows_[16]{}, *list_page_ = nullptr, *list_prev_ = nullptr, *list_next_ = nullptr, *dialogue_ = nullptr, *dialogue_text_ = nullptr, *dialogue_name_ = nullptr, *dialogue_next_ = nullptr, *portrait_ = nullptr, *alert_ = nullptr, *textbox_[kTextBoxes]{}, *side_[kSideBoxes]{}, *side_portrait_ = nullptr, *side_panel_ = nullptr, *native_ = nullptr, *native_rows_[kMaxRows]{}, *native_cursor_ = nullptr, *list_cursor_ = nullptr, *panel_ = nullptr, *summary_ = nullptr, *status_ = nullptr;
    Rml::Element* rows_[kMaxRows]{};
    Rml::Element* backdrop_ = nullptr;
    Rml::Element* info_ = nullptr;
    std::string info_html_;
    // A window drawn in the game's own layout from its glyph journal (rich_html columns): the moves list / advanced text boxes, the
    // collection menu. Selection bar on row `selected` (line 0 = title); page buttons; with `rows` the list rows are click areas.
    struct RichPanel { Rml::Element *box = nullptr, *prev = nullptr, *next = nullptr, *close = nullptr; std::string html; };
    void rich_panel(RichPanel& p, const Window* w, const Placement& pl, bool rows);
    RichPanel moves_panel_, coll_panel_, adv_panel_;
    std::array<RichPanel, eos::native_ui::kRichPanels> rmenu_panel_;
    std::string alert_html_, dialogue_html_, dialogue_name_html_, textbox_html_[kTextBoxes], side_html_[kSideBoxes];
    // The talk box's page as last drawn before it scrolls out (TextPage::scrolled): its text, its native height (measured on the first
    // scroll frame, -1 before) and the DS y where its last row ends.
    std::string dialogue_page_html_;
    float dialogue_page_h_ = -1.0f;
    int dialogue_page_bottom_ = 0;
    // Centred talk-box rows (signs, narration): where a row still printing starts, fixed when its first glyphs appear (key: glyph row y,
    // first glyph x), and the host font's width per DS px of the guest's, learnt from finished rows (the estimate for unprinted text).
    struct CentreRow { int start = 0; bool learnt = false; };
    std::map<std::pair<int,int>, CentreRow> centre_start_;
    float centre_ratio_ = 0.0f;
};
}
