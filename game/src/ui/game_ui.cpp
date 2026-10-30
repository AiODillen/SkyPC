#include "game_ui.hpp"
#include "host.hpp"
#include "ui.hpp"
#include <mutex>
#include <set>
#include <sstream>
namespace ui::game_ui {
namespace {
std::mutex mutex;
std::shared_ptr<const Snapshot> latest, displayed;
Panel displayed_panel{};
bool panel_visible = false;
std::optional<Action> queued;
PortraitView portrait_view;
Placement moves_placement;
bool captured = false;
Placement placement, dialogue_placement, list_placement; std::vector<Placement> text_placement;
const std::string source = [] { std::string s = R"(<rml><head><link type="text/rcss" href="res/rml/theme.rcss"/><style>
body { pointer-events: none; margin: 0px; width: 100%; height: 100%; font-family: var(--font-family-body); }
#native-ui-panel { display: block; position: absolute; background: #141c28ee; color: #ffffff;
 padding: 0px; font-size: 14px; pointer-events: auto; overflow: hidden; }
#native-ui-summary { display: block; height: 76px; padding: 4px; white-space: pre-wrap; }
#native-ui-status { display: block; height: 20px; padding-left: 4px; }
.native-ui-row { display: block; height: 28px; padding-left: 8px; background: #283c50; }
#native-list { display: none; position: absolute; background: #1b2a6bf2; border: 2dp #e8ecff; color: #ffffff;
 pointer-events: none; box-sizing: border-box; }
#native-list-title { display: block; border-bottom: 1dp #e8ecff; padding-left: 8px; }
.native-list-row { display: block; padding-left: 22px; white-space: pre; pointer-events: auto; }
.native-list-row.sel { color: #ffe36a; }
#native-list-page { display: block; text-align: right; padding-right: 8px; }
.native-list-arrow { display: none; position: absolute; top: 0px; width: 28px; text-align: center; pointer-events: auto; }
.native-list-arrow:hover { background: #3a52b8; cursor: pointer; }
#native-list-prev { right: 36px; } #native-list-next { right: 4px; }
#native-dlg { display: none; position: absolute; background: #1b2a6bf2; border: 2dp #e8ecff; color: #ffffff;
 pointer-events: none; box-sizing: border-box; white-space: normal; }
#native-moves { display: none; position: absolute; background: #1b2a6bf2; border: 2dp #e8ecff; color: #ffffff; pointer-events: none; box-sizing: border-box; overflow: hidden; }
.native-moves-arrow { display: none; position: absolute; bottom: 2px; width: 28px; text-align: center; pointer-events: auto; color: #ffffff; }
.native-moves-arrow:hover { background: #3a52b8; cursor: pointer; }

#native-moves .run { position: absolute; white-space: pre; }
#native-moves .selrow { position: absolute; left: 0px; right: 0px; background: #3a52b866; }
#native-portrait { display: none; position: absolute; background: #1b2a6b; border: 3dp #9ec4ff; border-radius: 4dp; box-sizing: border-box; pointer-events: none; }
.native-txt { display: none; position: absolute; background: #1b2a6bf2; border: 2dp #e8ecff; color: #ffffff;
 pointer-events: none; box-sizing: border-box; white-space: pre-wrap; }
#native-yn { display: none; position: absolute; background: #1b2a6b; border: 2dp #e8ecff; color: #ffffff;
 font-size: 18px; pointer-events: none; box-sizing: border-box; }
.native-yn-row { display: block; padding-left: 22px; pointer-events: auto; }
.native-yn-row.sel { color: #ffe36a; }
.native-yn-row.disabled { color: #8a92ad; }
.native-yn-row.disabled:hover { background: transparent; cursor: default; }
.native-yn-row:hover, .native-list-row:hover { background: #3a52b8; cursor: pointer; }
</style></head><body><div id="native-ui-panel"><div id="native-ui-summary"/><div id="native-ui-status"/>
@@DROWS@@
</div>
<div id="native-list"><div id="native-list-title"/><div id="native-list-0" class="native-list-row"/><div id="native-list-1" class="native-list-row"/><div id="native-list-2" class="native-list-row"/><div id="native-list-3" class="native-list-row"/><div id="native-list-4" class="native-list-row"/><div id="native-list-5" class="native-list-row"/><div id="native-list-6" class="native-list-row"/><div id="native-list-7" class="native-list-row"/><div id="native-list-8" class="native-list-row"/><div id="native-list-9" class="native-list-row"/><div id="native-list-10" class="native-list-row"/><div id="native-list-11" class="native-list-row"/><div id="native-list-12" class="native-list-row"/><div id="native-list-13" class="native-list-row"/><div id="native-list-14" class="native-list-row"/><div id="native-list-15" class="native-list-row"/><div id="native-list-page"/><div id="native-list-prev" class="native-list-arrow">&lt;</div><div id="native-list-next" class="native-list-arrow">&gt;</div></div>
<div id="native-dlg"/><div id="native-portrait"/><div id="native-moves"></div><div id="native-moves-prev" class="native-moves-arrow">&lt;</div><div id="native-moves-next" class="native-moves-arrow">&gt;</div>
<div id="native-txt0" class="native-txt"/><div id="native-txt1" class="native-txt"/><div id="native-txt2" class="native-txt"/><div id="native-txt3" class="native-txt"/>
<div id="native-yn">@@NROWS@@</div>
</body></rml>)"; 
  std::string d, n; for (uint32_t i = 0; i < kMaxRows; ++i) { d += "<div id=\"native-ui-row-"+std::to_string(i)+"\" class=\"native-ui-row\"/>"; n += "<div id=\"native-yn-"+std::to_string(i)+"\" class=\"native-yn-row\"/>"; }
  s.replace(s.find("@@DROWS@@"),9,d); s.replace(s.find("@@NROWS@@"),9,n); return s; }();
void queue_page(const std::shared_ptr<const Snapshot>& s, bool next) {
    if (!s) return;
    const auto* w = s->target();
    if (!w || w->pages < 2) return;
    queued = Action{w->key,w->page,next ? kPageNext : kPagePrev,0};
}
void queue(const std::shared_ptr<const Snapshot>& s, int r) {
    if (!s || r < 0) return;
    const auto* w = s->target();
    if (!w || size_t(r) >= w->rows.size() || !w->rows[r].enabled) return;
    queued = Action{w->key,w->page,uint32_t(r),w->rows[r].identity};
}
}
void set_placement(const Placement& p,const Placement& d,const Placement& l,const std::vector<Placement>& t) { std::lock_guard lock(mutex); text_placement = t; placement = p; dialogue_placement = d; list_placement = l; }
void set_moves_placement(const Placement& p) { std::lock_guard lock(mutex); moves_placement = p; }
void set_portrait(const PortraitView& v) { std::lock_guard lock(mutex); portrait_view = v; }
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
    native_ = mDocument->GetElementById("native-yn");
    dialogue_ = mDocument->GetElementById("native-dlg"); portrait_ = mDocument->GetElementById("native-portrait"); moves_ = mDocument->GetElementById("native-moves");
    moves_prev_ = mDocument->GetElementById("native-moves-prev"); moves_next_ = mDocument->GetElementById("native-moves-next");
    listen(moves_prev_,Rml::EventId::Click,[this](Rml::Event& e) { if (!any_document_visible()) { std::lock_guard lock(mutex); queue_page(shown_,false); } e.StopPropagation(); });
    listen(moves_next_,Rml::EventId::Click,[this](Rml::Event& e) { if (!any_document_visible()) { std::lock_guard lock(mutex); queue_page(shown_,true); } e.StopPropagation(); }); for (int i = 0; i < 4; ++i) textbox_[i] = mDocument->GetElementById("native-txt"+std::to_string(i));
    list_ = mDocument->GetElementById("native-list"); list_title_ = mDocument->GetElementById("native-list-title");
    list_page_ = mDocument->GetElementById("native-list-page");
    list_prev_ = mDocument->GetElementById("native-list-prev"); list_next_ = mDocument->GetElementById("native-list-next");
    listen(list_prev_,Rml::EventId::Click,[this](Rml::Event& e) { if (!any_document_visible()) { std::lock_guard lock(mutex); queue_page(shown_,false); } e.StopPropagation(); });
    listen(list_next_,Rml::EventId::Click,[this](Rml::Event& e) { if (!any_document_visible()) { std::lock_guard lock(mutex); queue_page(shown_,true); } e.StopPropagation(); });
    for (uint32_t i = 0; i < 16; ++i) {
        list_rows_[i] = mDocument->GetElementById("native-list-"+std::to_string(i));
        listen(list_rows_[i],Rml::EventId::Click,[this,i](Rml::Event& e) {
            if (!any_document_visible()) { std::lock_guard lock(mutex); queue(shown_,i); }
            e.StopPropagation();
        });
    }
    for (uint32_t i = 0; i < kMaxRows; ++i) native_rows_[i] = mDocument->GetElementById("native-yn-"+std::to_string(i));
    for (uint32_t i = 0; i < kMaxRows; ++i) {
        // A click on a native row is the same queued action as a click on the diagnostic row: the router turns it into ordinary DS input.
        listen(native_rows_[i],Rml::EventId::Click,[this,i](Rml::Event& e) {
            if (!any_document_visible()) { std::lock_guard lock(mutex); queue(shown_,i); }
            e.StopPropagation();
        });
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
    Placement pl; { std::lock_guard lock(mutex); pl = placement; }
    const auto* nm = shown_->menu();
    const bool yn = nm && pl.valid && !nm->rows.empty() && !any_document_visible();
    set_display(native_,yn ? Rml::Style::Display::Block : Rml::Style::Display::None);
    if (yn) {
        // Mirrors the DS window: same size, same row order; drawn from the snapshot only (labels, selection, enabled state).
        native_->SetProperty("left",std::to_string(int(pl.x))+"px"); native_->SetProperty("top",std::to_string(int(pl.y))+"px");
        native_->SetProperty("width",std::to_string(int(pl.w))+"px"); native_->SetProperty("height",std::to_string(int(pl.h))+"px");
        native_->SetProperty("padding",std::to_string(int(pl.pad))+"px");
        const int rowh = int((pl.h-2*pl.pad-4)/int(nm->rows.size()));
        native_->SetProperty("font-size",std::to_string(std::max(12,int(rowh*0.42f)))+"px");
        for (uint32_t i = 0; i < kMaxRows; ++i) {
            set_display(native_rows_[i],i < nm->rows.size() ? Rml::Style::Display::Block : Rml::Style::Display::None);
            if (i >= nm->rows.size()) continue;
            native_rows_[i]->SetProperty("height",std::to_string(rowh)+"px"); native_rows_[i]->SetProperty("line-height",std::to_string(rowh)+"px");
            native_rows_[i]->SetClass("sel",nm->selected == uint32_t(i));
            native_rows_[i]->SetClass("disabled",!nm->rows[i].enabled);
            set_text_content(native_rows_[i],std::string(nm->selected == uint32_t(i) ? "> " : "  ")+nm->rows[i].label);
        }
    }
    const auto* lst = shown_->list();
    Placement lp; { std::lock_guard lock(mutex); lp = list_placement; }
    set_display(list_,lst && lp.valid && !any_document_visible() ? Rml::Style::Display::Block : Rml::Style::Display::None);
    if (lst && lp.valid) {
        // Line 0 of the glyph journal is the title, the next `visible` lines are the rows of the current page (selection = index on page).
        const auto lines = Snapshot::dialogue_lines(*lst);
        const size_t nrows = std::min<size_t>(lines.size() > 0 ? lines.size()-1 : 0,16);
        list_->SetProperty("left",std::to_string(int(lp.x))+"px"); list_->SetProperty("top",std::to_string(int(lp.y))+"px");
        list_->SetProperty("width",std::to_string(int(lp.w))+"px"); list_->SetProperty("height",std::to_string(int(lp.h))+"px");
        const int rowh = std::max(14,int(lp.h/float(std::max<uint32_t>(lst->visible,8)+3)));
        list_->SetProperty("font-size",std::to_string(std::max(12,int(rowh*0.6f)))+"px");
        for (auto* e : {list_title_,list_page_}) { e->SetProperty("height",std::to_string(rowh)+"px"); e->SetProperty("line-height",std::to_string(rowh)+"px"); }
        set_text_content(list_title_,lines.empty() ? "" : lines[0]);
        for (uint32_t i = 0; i < 16; ++i) {
            set_display(list_rows_[i],i < nrows ? Rml::Style::Display::Block : Rml::Style::Display::None);
            if (i >= nrows) continue;
            list_rows_[i]->SetProperty("height",std::to_string(rowh)+"px"); list_rows_[i]->SetProperty("line-height",std::to_string(rowh)+"px");
            list_rows_[i]->SetClass("sel",lst->selected == i);
            set_text_content(list_rows_[i],std::string(lst->selected == i ? "> " : "  ")+lines[1+i]);
        }
        for (auto* e : {list_prev_,list_next_}) {
            set_display(e,lst->pages > 1 ? Rml::Style::Display::Block : Rml::Style::Display::None);
            e->SetProperty("height",std::to_string(rowh)+"px"); e->SetProperty("line-height",std::to_string(rowh)+"px");
        }
        set_text_content(list_page_,"");  // the title line already carries "(page/pages)"
    }
    const auto* dlg = shown_->dialogue();
    Placement dp; { std::lock_guard lock(mutex); dp = dialogue_placement; }
    set_display(dialogue_,dlg && dp.valid && !any_document_visible() ? Rml::Style::Display::Block : Rml::Style::Display::None);
    if (dlg && dp.valid) {
        // Text is the guest's own glyph journal (what it has drawn so far), one line per glyph row; reveal and page waits follow the guest.
        const auto lines = Snapshot::dialogue_lines(*dlg);
        dialogue_->SetProperty("left",std::to_string(int(dp.x))+"px"); dialogue_->SetProperty("top",std::to_string(int(dp.y))+"px");
        dialogue_->SetProperty("width",std::to_string(int(dp.w))+"px"); dialogue_->SetProperty("height",std::to_string(int(dp.h))+"px");
        dialogue_->SetProperty("padding",std::to_string(int(dp.h*0.08f))+"px"); 
        dialogue_->SetProperty("font-size",std::to_string(std::max(12,int(dp.h*0.17f)))+"px");
        dialogue_->SetProperty("line-height",std::to_string(std::max(14,int(dp.h*0.22f)))+"px");
        std::string t; for (size_t i = 0; i < lines.size(); ++i) t += (i ? " " : "") + lines[i]; // re-wrapped to the box width (the guest wrapped at the DS width)
        set_text_content(dialogue_,t);
    }
    PortraitView pv; { std::lock_guard lock(mutex); pv = portrait_view; }
    const bool pon = pv.valid && shown_->portrait() && get_portrait_image(pv.key) && !any_document_visible();
    set_display(portrait_,pon ? Rml::Style::Display::Block : Rml::Style::Display::None);
    if (pon) {
        portrait_->SetProperty("left",std::to_string(int(pv.place.x))+"px"); portrait_->SetProperty("top",std::to_string(int(pv.place.y))+"px");
        portrait_->SetProperty("width",std::to_string(int(pv.place.w))+"px"); portrait_->SetProperty("height",std::to_string(int(pv.place.h))+"px");
        portrait_->SetProperty("decorator","image("+portrait_source(pv.key)+" contain)");
    }
    const auto* mv = shown_->moves();
    Placement mp; { std::lock_guard lock(mutex); mp = moves_placement; }
    set_display(moves_,mv && mp.valid && !any_document_visible() ? Rml::Style::Display::Block : Rml::Style::Display::None);
    if (!(mv && mp.valid && !any_document_visible())) { set_display(moves_prev_,Rml::Style::Display::None); set_display(moves_next_,Rml::Style::Display::None); }
    if (mv && mp.valid) {
        moves_->SetProperty("left",std::to_string(int(mp.x))+"px"); moves_->SetProperty("top",std::to_string(int(mp.y))+"px");
        moves_->SetProperty("width",std::to_string(int(mp.w))+"px"); moves_->SetProperty("height",std::to_string(int(mp.h))+"px");
        const float s = mp.w / float(mv->width);  // DS px -> window px
        // Palette index of the glyph colour -> RGB (decimal, as in the glyph trace: 23 normal, 28 hero name, 32 move names/PP).
        const auto rgb = [](uint8_t c) { switch (c) { case 28: return "#5ec8ff"; case 32: return "#4cff58"; default: return "#ffffff"; } };
        const auto runs = Snapshot::runs(*mv);
        std::set<int> ys; for (const auto& r : runs) ys.insert(r.y);
        std::string html; int row = -1, idx = 0;
        for (int y : ys) { if (idx > 0 && uint32_t(idx-1) == mv->selected) row = y; ++idx; }  // line 0 = header, then one line per move
        if (row >= 0) html += "<div class=\"selrow\" style=\"top:"+std::to_string(int((row-2)*s))+"px;height:"+std::to_string(int(14*s))+"px\"/>";
        for (const auto& r : runs) {
            std::string t; for (char ch : r.text) { if (ch == '&') t += "&amp;"; else if (ch == '<') t += "&lt;"; else t += ch; }
            html += "<div class=\"run\" style=\"left:"+std::to_string(int(r.x*s))+"px;top:"+std::to_string(int((r.y-1)*s))+"px;font-size:"+std::to_string(int(11*s))
                + "px;color:"+rgb(r.colour)+"\">"+t+"</div>";
        }
        // The arrows sit outside the panel element (it clips): at its bottom right, shown only while the page action would be accepted.
        const auto* tgt = shown_->target();
        for (auto* e : {moves_prev_,moves_next_}) {
            set_display(e,tgt == mv && mv->pages > 1 ? Rml::Style::Display::Block : Rml::Style::Display::None);
            e->SetProperty("top",std::to_string(int(mp.y+mp.h-int(16*s)-4))+"px"); e->SetProperty("height",std::to_string(int(16*s))+"px"); e->SetProperty("line-height",std::to_string(int(16*s))+"px");
            e->SetProperty("font-size",std::to_string(int(11*s))+"px");
        }
        moves_prev_->SetProperty("left",std::to_string(int(mp.x+mp.w-68))+"px"); moves_next_->SetProperty("left",std::to_string(int(mp.x+mp.w-34))+"px");
        if (html != moves_html_) { moves_html_ = html; moves_->SetInnerRML(html); }
    }
    const auto tbs = shown_->textboxes();
    std::vector<Placement> tps; { std::lock_guard lock(mutex); tps = text_placement; }
    for (size_t k = 0; k < 4; ++k) {
        const bool on = k < tbs.size() && k < tps.size() && tps[k].valid && !any_document_visible();
        set_display(textbox_[k],on ? Rml::Style::Display::Block : Rml::Style::Display::None);
        if (!on) continue;
        const auto& tp = tps[k];
        const auto lines = Snapshot::dialogue_lines(*tbs[k]);
        textbox_[k]->SetProperty("left",std::to_string(int(tp.x))+"px"); textbox_[k]->SetProperty("top",std::to_string(int(tp.y))+"px");
        textbox_[k]->SetProperty("width",std::to_string(int(tp.w))+"px"); textbox_[k]->SetProperty("height",std::to_string(int(tp.h))+"px");
        const float line = tp.h / float(std::max<size_t>(lines.size(),1)+0.6f);
        textbox_[k]->SetProperty("padding",std::to_string(int(line*0.2f))+"px");
        textbox_[k]->SetProperty("font-size",std::to_string(std::max(12,int(std::min(line*0.62f,tp.w/24.0f))))+"px");
        textbox_[k]->SetProperty("line-height",std::to_string(std::max(14,int(line)))+"px");
        std::string t; for (size_t i = 0; i < lines.size(); ++i) t += (i ? "\n" : "") + lines[i];
        set_text_content(textbox_[k],t);
    }
    std::string result;
    if (w && w->has_cancel_result) {
        result = "result: " + std::string(w->has_result ? (w->cancelled ? "cancel" : "choice") : "none") + ", cancel value " + std::to_string(w->cancel_result);
        if (w->has_result && !w->cancelled) result += ", chosen " + std::to_string(w->chosen_result);
    }
    set_text_content(status_,w ? (result.empty() ? "Click a row: ordinary guest input" : result) : "Original UI; no verified input target");
    for (uint32_t i = 0; i < kMaxRows; ++i) {
        const bool row = w && i < w->rows.size();
        set_display(rows_[i],row ? Rml::Style::Display::Block : Rml::Style::Display::None);
        if (row) set_text_content(rows_[i],std::string(w->selected == uint32_t(i) ? "> " : "  ")+w->rows[i].label+(w->rows[i].enabled ? "" : " (disabled)"));
    }
}
}
