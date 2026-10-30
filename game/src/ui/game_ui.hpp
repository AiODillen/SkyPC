#pragma once
#include "document.hpp"
#include "../native_ui_model.hpp"
#include <optional>
namespace ui::game_ui {
using namespace eos::native_ui;
void publish(std::shared_ptr<const Snapshot> snapshot);
// Shadow mode: where the original two-row menu sits in host pixels (window px). The native copy is drawn beside it, so the
// original stays visible for comparison. Supported mode instead covers the original (frame included; `pad` is the frame's width in
// host pixels) with the opaque native panel; the guest still draws underneath and still owns input. `valid` false (or mode off) hides the native panel.
struct Placement { bool valid = false; float x = 0, y = 0, w = 0, h = 0, pad = 0; };
void set_placement(const Placement& placement);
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
    Rml::Element *native_ = nullptr, *native_rows_[2]{}, *panel_ = nullptr, *summary_ = nullptr, *status_ = nullptr;
    Rml::Element* rows_[2]{};
};
}
