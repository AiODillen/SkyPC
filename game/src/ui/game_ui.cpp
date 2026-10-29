#include "game_ui.hpp"
#include "host.hpp"
#include <mutex>
#include <sstream>
namespace ui::game_ui {
namespace {
std::mutex mutex;
std::shared_ptr<const Snapshot> latest, displayed;
Panel displayed_panel{};
bool panel_visible = false;
std::optional<Action> queued;
bool captured = false;
constexpr const char* source = R"(<rml><head><link type="text/rcss" href="res/rml/theme.rcss"/><style>
body { pointer-events: none; margin: 0px; width: 100%; height: 100%; font-family: var(--font-family-body); }
#native-ui-panel { display: block; position: absolute; background: #141c28ee; color: #ffffff;
 padding: 0px; font-size: 14px; pointer-events: auto; overflow: hidden; }
#native-ui-summary { display: block; height: 76px; padding: 4px; white-space: pre-wrap; }
#native-ui-status { display: block; height: 20px; padding-left: 4px; }
.native-ui-row { display: block; height: 28px; padding-left: 8px; background: #283c50; }
</style></head><body><div id="native-ui-panel"><div id="native-ui-summary"/><div id="native-ui-status"/>
<div id="native-ui-row-0" class="native-ui-row"/><div id="native-ui-row-1" class="native-ui-row"/>
</div></body></rml>)";
void queue(const std::shared_ptr<const Snapshot>& s, int r) {
    if (!s || r < 0) return;
    const auto* w = s->target();
    if (!w || size_t(r) >= w->rows.size() || !w->rows[r].enabled) return;
    queued = Action{w->key,w->page,uint32_t(r),w->rows[r].identity};
}
}
void publish(std::shared_ptr<const Snapshot> s) { std::lock_guard lock(mutex); latest = std::move(s); if (!latest) queued.reset(); }
std::optional<Action> take_action() { std::lock_guard lock(mutex); auto a = queued; queued.reset(); return a; }
void clear_actions() { std::lock_guard lock(mutex); queued.reset(); }
bool pointer_captured() { return captured; }
void release_pointer() { captured = false; }
bool pointer(const SDL_Event& e, float ratio) {
    if ((e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP)
        && (!host::window() || e.button.windowID != SDL_GetWindowID(host::window()))) return false;
    if (e.type == SDL_EVENT_MOUSE_MOTION && (!host::window() || e.motion.windowID != SDL_GetWindowID(host::window()))) return false;
    if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) {
        std::lock_guard lock(mutex);
        if (!displayed || !panel_visible) return false;
        const auto p = displayed_panel;
        const float x = e.button.x*ratio, y = e.button.y*ratio;
        if (!p.contains(x,y)) return false;
        captured = true;
        if (y >= p.y+104) queue(displayed,int((y-p.y-104)/28));
        return true;
    }
    if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && captured) { captured = false; return true; }
    return e.type == SDL_EVENT_MOUSE_MOTION && captured;
}
Diagnostic::Diagnostic() : Document(source,true,DocumentScope::Overlay) {
    panel_ = mDocument->GetElementById("native-ui-panel");
    summary_ = mDocument->GetElementById("native-ui-summary"); status_ = mDocument->GetElementById("native-ui-status");
    for (int i = 0; i < 2; ++i) {
        rows_[i] = mDocument->GetElementById("native-ui-row-"+std::to_string(i));
        listen(rows_[i],Rml::EventId::Click,[this,i](Rml::Event& e) {
            if (!any_document_visible()) { std::lock_guard lock(mutex); queue(shown_,i); }
            e.StopPropagation();
        });
    }
}
void Diagnostic::show() { if (mDocument) mDocument->Show(Rml::ModalFlag::None,Rml::FocusFlag::None,Rml::ScrollFlag::None); }
void Diagnostic::update() {
    { std::lock_guard lock(mutex); shown_ = latest; }
    set_display(panel_,shown_ && !any_document_visible() ? Rml::Style::Display::Block : Rml::Style::Display::None);
    if (!shown_) { std::lock_guard lock(mutex); panel_visible = false; displayed.reset(); return; }
    const auto* w = shown_->target();
    const auto dimensions = host::context()->GetDimensions();
    const auto p = panel(dimensions.x,dimensions.y,w ? int(w->rows.size()) : 0);
    { std::lock_guard lock(mutex); displayed = shown_; displayed_panel = p; panel_visible = !any_document_visible(); }
    panel_->SetProperty("left",std::to_string(p.x)+"px"); panel_->SetProperty("top",std::to_string(p.y)+"px");
    panel_->SetProperty("width",std::to_string(p.width)+"px"); panel_->SetProperty("height",std::to_string(p.height)+"px");
    std::ostringstream text; text << "N1 observer | frame " << shown_->frame << "\n";
    for (const auto& v : shown_->windows) text << int(v.key.screen) << ':' << int(v.key.slot) << ' ' << kind_name(v.kind) << " g" << v.key.generation << "  ";
    set_text_content(summary_,text.str());
    set_text_content(status_,w ? "Click a row: ordinary guest input" : "Original UI; no verified input target");
    for (int i = 0; i < 2; ++i) {
        set_display(rows_[i],w ? Rml::Style::Display::Block : Rml::Style::Display::None);
        if (w) set_text_content(rows_[i],std::string(w->selected == uint32_t(i) ? "> " : "  ")+w->rows[i].label+(w->rows[i].enabled ? "" : " (disabled)"));
    }
}
}
