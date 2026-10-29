#pragma once
#include "document.hpp"
#include "../native_ui_model.hpp"
#include <optional>
namespace ui::game_ui {
using namespace eos::native_ui;
void publish(std::shared_ptr<const Snapshot> snapshot);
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
    Rml::Element *panel_ = nullptr, *summary_ = nullptr, *status_ = nullptr;
    Rml::Element* rows_[2]{};
};
}
