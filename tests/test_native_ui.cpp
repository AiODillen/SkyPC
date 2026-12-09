#include "native_ui_model.hpp"
#include "input_script.hpp"
#include <array>
#include <cstdlib>
#include <algorithm>
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " << #x << "\n"; std::abort(); } } while (0)
#include <filesystem>
#include <iostream>
using namespace eos::native_ui;
namespace {
struct Fixture {
    std::vector<uint8_t> ram = std::vector<uint8_t>(0x400000);
    void put(uint32_t a,uint32_t v,int n=4) { for(int i=0;i<n;++i) ram.at(a-0x02000000+i)=v>>(8*i); }
    Read reader() { return [this](uint32_t a,uint8_t* p,size_t n) { if(a<0x02000000||a>0x02400000-n)return false; std::copy_n(ram.data()+a-0x02000000,n,p); return true; }; }
    void window(int slot,int screen,uint32_t fn=0x0202B8BC) {
        uint32_t w=window_list+slot*window_stride,p=0x02100000+slot*0x1000,items=p+0x400;
        put(w,fn);put(w+8,screen,1);put(w+12,p);put(w+0xB6,2,1);
        put(p+0x19C,4);put(p+0x14,0x00308013);put(p+0xC4,2);put(p+0xC8,2);put(p+0xD0,1);put(p+0xD4,2);put(p+0x198,items);
        for (int r=0;r<2;++r) { put(items+r*260,'A'+r,1);put(items+r*260+256,71+r); }
    }
};
Action action(const Snapshot& s,int row=0) { const auto& w=*s.target();return {w.key,w.page,uint32_t(row),w.rows[row].identity}; }
}
// A window the port took from the game must be among those it draws, however many of its kind are open at once.
static Window panel_window(int slot, Kind kind, uint32_t fn, bool rich = false) {
    Window w; w.key.slot = uint8_t(slot); w.kind = kind; w.fn = fn; w.width = 80; w.height = 48; w.state = kind == Kind::Alert ? 2 : 4; w.visible = 2; w.selected = 0;
    const bool menu = kind == Kind::SimpleMenu || kind == Kind::ParentMenu;
    w.drawable = menu || fn == 0x0202C058 || fn == 0x02031530; w.rich = rich;
    for (int line = 0; line < 2; ++line) { GlyphAtom g; g.requested_code = 'A'; g.x = 8; g.y = 4 + 13 * line; g.advance = 6; w.text.glyphs.push_back(g); }
    for (int r = 0; r < 2 && menu; ++r) { Row row; row.label = "A"; row.enabled = true; w.rows.push_back(row); }
    return w;
}
static bool all_drawn(Snapshot s) {
    stack_plain_menus(s);
    const auto d = s.drawn();
    bool ok = true;
    for (const auto& w : s.windows)
        if (std::none_of(d.begin(), d.end(), [&](const Window* o) { return o->key.slot == w.key.slot; })) {
            std::fprintf(stderr, "not drawn: slot %d %s\n", w.key.slot, kind_name(w.kind)); ok = false;
        }
    return ok;
}
static void test_everything_drawn() {
    const auto two = [](Window a, Window b) { Snapshot s; s.windows = {a, b}; return s; };
    // the job list's Delete: Yes/No over the job's actions
    CHECK(all_drawn(two(panel_window(0, Kind::ParentMenu, 0x0202AEF0), panel_window(1, Kind::ParentMenu, 0x0202AEF0))));
    {   // a coloured list under an action menu and its question (team list, member submenu, Yes/No)
        Snapshot s; s.windows = {panel_window(0, Kind::ParentMenu, 0x0202AEF0, true), panel_window(1, Kind::ParentMenu, 0x0202AEF0),
                                 panel_window(2, Kind::SimpleMenu, 0x0202B8BC)};
        CHECK(all_drawn(s));
    }
    CHECK(all_drawn(two(panel_window(0, Kind::ParentMenu, 0x0202AEF0, true), panel_window(1, Kind::SimpleMenu, 0x0202B8BC, true))));
    CHECK(all_drawn(two(panel_window(0, Kind::Inventory, 0x022BD7B4), panel_window(1, Kind::Inventory, 0x022BD7B4))));
    CHECK(all_drawn(two(panel_window(0, Kind::AdvancedMenu, 0x0202CAFC), panel_window(1, Kind::AdvancedMenu, 0x0202CAFC))));
    CHECK(all_drawn(two(panel_window(0, Kind::AdvancedMenu, 0x0202C058), panel_window(1, Kind::AdvancedMenu, 0x02031530))));
    CHECK(all_drawn(two(panel_window(0, Kind::AdvancedMenu, 0x02030DDC), panel_window(1, Kind::AdvancedMenu, 0x0202D90C))));
    CHECK(all_drawn(two(panel_window(0, Kind::Dialogue, 0x0202F77C), panel_window(1, Kind::Dialogue, 0x0202F77C))));
    CHECK(all_drawn(two(panel_window(0, Kind::Alert, 0x02030568), panel_window(1, Kind::Alert, 0x02030568))));
}

// The job lists' Job Summary: the DS's other screen holds a TextBox filled by the mission-details callbacks (EU 0x0206A058 /
// 0x02069E84); other text boxes (the board's "A: Receive" hint, descriptions) are not summaries.
static void test_job_summary() {
    const auto capture = [](uint32_t callback, int screen, bool printed) {
        Fixture f; Model model;
        const uint32_t w = window_list, p = 0x02100000;
        f.put(w, 0x0202FD50); f.put(w+4, 2, 1); f.put(w+5, 2, 1); f.put(w+6, 28, 1); f.put(w+7, 20, 1); f.put(w+8, screen, 1);
        f.put(w+12, p); f.put(w+0xB6, 2, 1); f.put(p+4, callback);
        if (printed) { GlyphAtom g; g.requested_code = 'J'; g.x = 8; g.y = 4; g.advance = 6; g.asset = std::make_shared<GlyphAsset>(); model.record_glyph(0, p, 0x0202FD50, g); }
        return model.capture(f.reader(), 1);
    };
    for (const uint32_t callback : {0x0206A058u, 0x02069E84u}) {
        const auto s = capture(callback, 1, true);
        CHECK(s->job_summary() && s->job_summary()->width == 224 && s->job_summary()->height == 160);
        CHECK(s->textboxes().empty()); // (the other screen's box: only the job layout draws it)
    }
    CHECK(!capture(0x02069A80, 1, true)->job_summary()); // another text box
    CHECK(!capture(0x0206A058, 1, false)->job_summary()); // not printed yet
    CHECK(!capture(0x0206A058, 0, true)->job_summary()); // on the list's own screen it is an ordinary text box
    CHECK(capture(0x0206A058, 0, true)->textboxes().size() == 1);
}

// The Recycle Shop's item name, Trade Requirement and Info boxes: three text boxes of the DS's other screen, known by the
// function at +8 of their parameters (EU overlay 0x0238C40C / 0x0238C580 / 0x0238C5F4).
static void test_side_boxes() {
    const auto capture = [](std::initializer_list<uint32_t> functions, int screen) {
        Fixture f; Model model; int i = 0;
        for (const uint32_t fn : functions) {
            const uint32_t w = window_list + i*window_stride, p = 0x02100000 + i*0x100;
            f.put(w, 0x0202FD50); f.put(w+4, 2, 1); f.put(w+5, 2, 1); f.put(w+6, 28, 1); f.put(w+7, 7, 1); f.put(w+8, screen, 1);
            f.put(w+12, p); f.put(w+0xB6, 2, 1); f.put(p+8, fn);
            GlyphAtom g; g.requested_code = 'I'; g.x = 8; g.y = 4; g.advance = 6; g.asset = std::make_shared<GlyphAsset>(); model.record_glyph(i, p, 0x0202FD50, g);
            ++i;
        }
        return model.capture(f.reader(), 1);
    };
    const auto shop = capture({0x0238C40Cu, 0x0238C580u, 0x0238C5F4u}, 1);
    CHECK(shop->side_boxes().size() == 3);
    CHECK(shop->textboxes().empty()); // (the other screen's boxes: only the layout beside the list draws them)
    CHECK(capture({0x0238C40Cu, 0x0238C580u, 0x0238C5F4u}, 0)->side_boxes().empty()); // on the list's own screen: ordinary boxes
    CHECK(capture({0x02069A80u}, 1)->side_boxes().empty()); // another text box
    {   // a team member's summary beside the team list: its header and stats boxes (callbacks at +4: EU 0x0203D118, 0x0203D2C8)
        Fixture f; Model model; int i = 0;
        for (const uint32_t cb : {0x0203D118u, 0x0203D2C8u}) {
            const uint32_t w = window_list + i*window_stride, p = 0x02100000 + i*0x100;
            f.put(w, 0x0202FD50); f.put(w+4, 2, 1); f.put(w+5, 3, 1); f.put(w+6, 28, 1); f.put(w+7, 4, 1); f.put(w+8, 1, 1);
            f.put(w+12, p); f.put(w+0xB6, 2, 1); f.put(p+4, cb);
            GlyphAtom g; g.requested_code = 'S'; g.x = 8; g.y = 4; g.advance = 6; g.asset = std::make_shared<GlyphAsset>(); model.record_glyph(i, p, 0x0202FD50, g);
            ++i;
        }
        const auto s = model.capture(f.reader(), 1);
        CHECK(s->side_boxes().size() == 2);
        for (const auto* w : s->side_boxes()) CHECK(w->side_merged); // one panel, not two overlapping ones
    }
    for (const auto* w : shop->side_boxes()) CHECK(!w->side_merged);
    {
    }
}

// A password's letters (each in a place of its own) against ordinary text.
static void test_spaced_rows() {
    Window w;
    const auto row = [&](int y, std::initializer_list<std::pair<int,char>> glyphs) {
        for (const auto& [x, c] : glyphs) { GlyphAtom g; g.requested_code = uint32_t(c); g.x = x; g.y = y; g.advance = 6; w.text.glyphs.push_back(g); }
    };
    row(4, {{8,'J'},{14,'o'},{20,'b'},{30,'S'},{36,'u'},{42,'m'},{50,'m'},{58,'a'},{64,'r'},{70,'y'},{76,'!'}});
    row(130, {{20,'J'},{30,'N'},{40,'0'},{50,'9'},{60,'3'},{70,'9'},{80,'='},{90,'&'},{100,'W'},{110,'M'},{124,'1'}});
    row(150, {{20,'A'},{40,'B'}});
    CHECK(Snapshot::spaced_rows(w) == std::set<int>{130});
}

int main() {
    test_everything_drawn();
    test_spaced_rows();
    test_job_summary();
    test_side_boxes();
    Fixture f; Model model; f.window(0,0);
    auto s=model.capture(f.reader(),1); CHECK(s->target());CHECK(s->target()->rows[1].result==72);
    CHECK(model.key_for(f.reader(),0)==s->target()->key);
    {   Fixture f;Model model;f.window(0,0); // Multi-row single-page SimpleMenus (questionnaire) are targets too; oversize/page mismatches are not.
        const uint32_t p=0x02100000,items=p+0x400;
        f.put(items+2*260,'C',1);f.put(items+2*260+256,73);f.put(p+0xD4,3);f.put(p+0xC4,3);
        auto r=model.capture(f.reader(),1);CHECK(r->target()&&r->target()->rows.size()==3&&r->target()->rows[2].result==73);
        f.put(p+0xC4,2);r=model.capture(f.reader(),1);CHECK(!r->target()); // visible != count: paginated/scrolling
        f.put(p+0xC4,9);f.put(p+0xD4,9);r=model.capture(f.reader(),1);CHECK(!r->target()); // beyond kMaxRows
    }
    {   Fixture f;Model model;f.window(0,0); // Text-map ownership: a completed map write binds to the live allocation and stays current only while the rectangle matches.
        const uint32_t w=window_list,p=0x02100000;
        f.put(w+4,5,1);f.put(w+5,6,1);f.put(w+6,4,1);f.put(w+7,3,1);f.put(w+0x30,0x20,2);
        CHECK(!model.capture(f.reader(),1)->windows[0].text_map);
        model.record_text_map(0,p,0x0202B8BC,{0,5,6,4,3,0,0x20,false,true});
        auto r=model.capture(f.reader(),1);CHECK(r->windows[0].text_map&&r->windows[0].text_map_current);
        f.put(w+6,5,1);r=model.capture(f.reader(),1);CHECK(r->windows[0].text_map&&!r->windows[0].text_map_current);
        f.put(w+6,4,1);model.invalidate(0);r=model.capture(f.reader(),1);CHECK(!r->windows[0].text_map);
        model.record_text_map(0,p,0x0202B8BC,{0,5,6,4,3,0,0x20,false,true});
        model.record_text_map(0,p+4,0x0202B8BC,{0,5,6,4,3,0,0x20,false,true}); // contents changed: previous allocation revoked
        CHECK(!model.capture(f.reader(),1)->windows[0].text_map_current);
        model.invalidate(0);
    }
    {   // Result protocol: terminator row (empty label) holds the cancel value; +0x1A0/+0x1A1 flag a choice / a cancel.
        f.put(0x02100400+2*260+256,2);
        auto r=model.capture(f.reader(),1);const auto& w=*r->target();
        CHECK(w.has_cancel_result&&w.cancel_result==2&&!w.has_result&&!w.cancelled&&w.chosen_result==71);
        f.put(0x021001A0,1,1);f.put(0x021001A1,1,1);f.put(0x021000C0,1);f.put(0x0210019C,5);
        r=model.capture(f.reader(),1);CHECK(!r->target()&&r->windows[0].has_result&&r->windows[0].cancelled&&r->windows[0].chosen_result==72);
        f.put(0x021001A0,0,1);f.put(0x021001A1,0,1);f.put(0x021000C0,0);f.put(0x0210019C,4);
    }
    CHECK(!model.key_for(f.reader(),-1) && !model.key_for(f.reader(),20) && !model.key_for(f.reader(),1));
    auto same=model.capture(f.reader(),1,{},[](Window& w){w.draw.cursor_calls=7;});
    CHECK(same->target()->key==s->target()->key && same->target()->draw.cursor_calls==7);
    CHECK(s->target()->draw.cursor_calls==0); // Decoration owns its result and does not mutate old snapshots.
    auto a=action(*s,1); Router router;CHECK(router.request(*s,a));
    auto retained=s; f.put(0x02100400,'Z',1);s=model.capture(f.reader(),2);
    CHECK(retained->target()->rows[0].label=="A"); // copied, immutable data
    // Changing the target row, same slot/pointer, must cancel.
    f.put(0x02100400+260,'X',1);s=model.capture(f.reader(),3);CHECK(!router.resolve(*s,{},false,false,false).held);CHECK(!router.pending());
    a=action(*s,1); CHECK(router.request(*s,a));
    s=model.capture(f.reader(),4);auto output=router.resolve(*s,{},false,false,false);CHECK(output.held==128&&output.pressed==128&&!output.touch);
    s=model.capture(f.reader(),5);CHECK(!router.resolve(*s,{},false,false,false).held);
    f.put(0x021000C0,1);s=model.capture(f.reader(),8);output=router.resolve(*s,{},false,false,false);CHECK(output.held==1&&!router.pending());
    // A recorder replay contains the resolved DS inputs, not host clicks.
    auto path=std::filesystem::temp_directory_path()/"skypc-native-ui-input.txt";
    { input_script::Recorder rec;CHECK(rec.open(path));rec.add(4,128,128,false,0,0,0,0);rec.add(5,0,0,false,0,0,0,0);rec.add(8,output.held,output.pressed,false,0,0,0,0); }
    input_script::Script script;std::string error;CHECK(input_script::load(path,script,error));CHECK(!script.steps.empty());std::filesystem::remove(path);
    // Deletion/reallocation at an identical address, even between frame snapshots.
    auto old=action(*s);model.invalidate(0);model.invalidate(0);s=model.capture(f.reader(),9);CHECK(!router.request(*s,old));
    // Clear, overlay change, detach/replay reset each revoke identities.
    for(int mode=0;mode<3;++mode){old=action(*s);if(mode==0)model.invalidate(0);if(mode==1)model.scene(1ull<<11);if(mode==2)model.reset();s=model.capture(f.reader(),10+mode);CHECK(!router.request(*s,old));}
    // Both engines and ambiguous nested menus.
    f.window(1,1);s=model.capture(f.reader(),14);CHECK(s->windows.size()==2&&s->windows[1].key.screen==1&&!s->target());
    f.put(window_list+window_stride+0xB6,0,1);s=model.capture(f.reader(),15);CHECK(s->target());
    // Page changes invalidate a pending action, unsupported paginated menus remain original.
    CHECK(router.request(*s,action(*s)));f.put(0x021000CC,1);s=model.capture(f.reader(),16);CHECK(!s->target());router.resolve(*s,{},false,false,false);CHECK(!router.pending());f.put(0x021000CC,0);
    // Disabled-state pointer comes from the resolved input context, not guessed cfg padding.
    f.put(0x02100014,0x00308213);f.put(0x021000B0,0x02100800);f.put(0x02100800,3,1);s=model.capture(f.reader(),17);CHECK(s->target()&&!s->target()->rows[0].enabled);CHECK(!router.request(*s,action(*s,0)));
    f.put(0x02100800,0,1);s=model.capture(f.reader(),18);CHECK(router.request(*s,action(*s)));
    {   // The dungeon's move actions keep the option states on the stack, in DTCM; only bit 0 means unavailable (EU IsMenuOptionActive).
        auto main_ram=f.reader();uint8_t dtcm[2]={2,1};
        Read both=[&](uint32_t a,uint8_t* p,size_t n){if(a>=0x027E1C14&&a+n<=0x027E1C16){std::copy_n(dtcm+(a-0x027E1C14),n,p);return true;}return main_ram(a,p,n);};
        f.put(0x021000B0,0x027E1C14);auto r=model.capture(both,18);
        CHECK(r->target()&&r->target()->rows[0].enabled&&!r->target()->rows[1].enabled);
        f.put(0x021000B0,0x02100800);s=model.capture(f.reader(),18);
    }
    CHECK(!router.resolve(*s,{1,1,true,1,1},true,false,false).held&&!router.pending()); // F1 intercept
    CHECK(!router.resolve(*s,{1,1,true},false,true,false).touch); // held closing input released
    CHECK(router.request(*s,action(*s)));output=router.resolve(*s,{128,128,false},false,false,true);CHECK(output.held==128&&!router.pending()); // exclusive replay
    CHECK(router.request(*s,action(*s)));output=router.resolve(*s,{64,64,false},false,false,false);CHECK(output.held==64&&!router.pending()); // manual navigation wins
    // Invalid contents and overflowing row tables are bounded and non-actionable.
    f.put(window_list+12,0x023FFFFF);s=model.capture(f.reader(),19);CHECK(!s->target());
    f.window(0,0);f.put(0x02100198,0xFFFFFFF0);s=model.capture(f.reader(),20);CHECK(!s->target());
    f.window(0,0);auto good=f.reader();Read fail=[&](uint32_t a,uint8_t* p,size_t n){return a==window_list+19*window_stride ? false : good(a,p,n);};
    s=model.capture(fail,21);CHECK(!s->target()); // a missing header cannot expose a menu underneath
    f.put(0x02100400,'[',1);s=model.capture(f.reader(),22);CHECK(!s->target()); // unknown text atoms retain original UI
    f.window(0,0);s=model.capture(f.reader(),23);old=action(*s);f.window(0,1);s=model.capture(f.reader(),24);CHECK(!router.request(*s,old));
    // Render/request portrait fields differ. Only stable state 3 is a committed portrait candidate.
    f.window(0,0,0x0202FA00); f.put(0x02100004,3); f.put(0x02100008,25 | (4u<<16) | (7u<<24));
    f.put(0x02100014,0x01000101); f.put(0x02100018,99); f.put(0x02100029,0,1);
    s=model.capture(f.reader(),25); const auto portrait=s->windows[0];
    CHECK(portrait.portrait==25 && portrait.expression==4 && portrait.portrait_layout==7);
    CHECK(portrait.portrait_try_flip && portrait.portrait_has_flip && !portrait.portrait_flip && portrait.portrait_allow_default);
    CHECK(portrait.portrait_asset_candidate && portrait.original_owns_graphics);
    f.put(0x02100029,1,1);s=model.capture(f.reader(),26);CHECK(!s->windows[0].portrait_asset_candidate);
    CHECK(portrait.portrait_asset_candidate); // immutable metadata
    f.put(0x02100029,0,1);f.put(0x02100004,2);s=model.capture(f.reader(),27);CHECK(!s->windows[0].portrait_asset_candidate);
    f.put(0x02100004,3);
    Read bad_portrait=[&](uint32_t a,uint8_t* p,size_t n){return a==0x02100029 ? false : good(a,p,n);};
    s=model.capture(bad_portrait,28);CHECK(!s->windows[0].portrait_asset_candidate && s->windows[0].kind==Kind::Unknown);
    // Only completed glyph events enter owned snapshots. Clear/reallocation cannot retain a previous page's atoms.
    f.window(0,0);model.invalidate(0);model.clear_text(0,0x02100000,0x0202B8BC);
    auto asset=std::make_shared<GlyphAsset>();asset->record[2]=6;
    GlyphAtom g;g.requested_code=65;g.advance=6;g.asset=asset;
    model.record_glyph(0,0x02100000,0x0202B8BC,g);s=model.capture(f.reader(),29);
    CHECK(s->windows[0].text.from_clear && s->windows[0].text.glyphs.size()==1);
    auto page=s;model.invalidate(0);model.clear_text(0,0x02100000,0x0202B8BC);s=model.capture(f.reader(),30);
    CHECK(s->windows[0].text.glyphs.empty() && page->windows[0].text.glyphs.size()==1);
    model.record_glyph(0,0x02100000,0x0202B8BC,g);model.invalidate(0);s=model.capture(f.reader(),31);
    CHECK(s->windows[0].text.glyphs.empty() && !s->windows[0].text.from_clear);
    for(int i=0;i<2050;++i){auto h=g;h.x=i;model.record_glyph(0,0x02100000,0x0202B8BC,h);}
    s=model.capture(f.reader(),32);CHECK(s->windows[0].text.unsupported && s->windows[0].text.glyphs.size()==2048);
    model.reset();s=model.capture(f.reader(),33);CHECK(s->windows[0].text.glyphs.empty());
    {   // TextBox page turn vs a column drawn left of earlier text (dungeon team info: Belly/Money first, then names/HP at the left).
        Fixture a;Model m;const uint32_t p=0x02100000,fn=0x0202FD50;a.window(0,0,fn);m.clear_text(0,p,fn);
        const auto at=[&](int x,int y){GlyphAtom q=g;q.x=x;q.y=y;m.record_glyph(0,p,fn,q);};
        const auto count=[&](uint64_t f){return m.capture(a.reader(),f)->windows[0].text.glyphs.size();};
        at(115,0);at(121,0);at(115,12);at(160,12);  // right column
        at(4,0);at(10,0);at(4,12);                  // left column: kept with the right one
        CHECK(count(60)==7);
        at(160,12);CHECK(count(61)==7);             // redraw at the same place (play time): nothing else goes
        at(4,0);CHECK(count(62)==1);                // ordinary page turn (above, not right, overlapping): restart
        Model c;c.clear_text(0,p,fn);
        const auto cat=[&](int x,int y){GlyphAtom q=g;q.x=x;q.y=y;c.record_glyph(0,p,fn,q);};
        cat(80,0);cat(86,0);cat(80,12);             // centred page 1
        cat(60,0);CHECK(c.capture(a.reader(),63)->windows[0].text.glyphs.size()==4);  // wider page 2: looks like a left column
        cat(66,0);cat(72,0);cat(78,0);              // ... until it lands on page 1's text: page 1 goes
        CHECK(c.capture(a.reader(),64)->windows[0].text.glyphs.size()==4);
        Model d;d.clear_text(0,p,fn);  // a record box: title and lower labels first, then the label between them
        const auto dat=[&](int x,int y){GlyphAtom q=g;q.x=x;q.y=y;d.record_glyph(0,p,fn,q);};
        dat(8,2);dat(8,28);dat(8,54);dat(8,15);
        CHECK(d.capture(a.reader(),65)->windows[0].text.glyphs.size()==4);
    }
    {   // Alert box: overdraw at the same place replaces, pixel scrolls move/drop atoms, separators scroll too; shown in states 1-3 only.
        Fixture a;Model m;a.window(0,0,0x02030568);const uint32_t p=0x02100000;a.put(p+4,2);a.put(window_list+6,28,1);a.put(window_list+7,5,1);
        m.clear_text(0,p,0x02030568);
        auto big=std::make_shared<GlyphAsset>();big->record[2]=6;big->height=11;
        GlyphAtom x;x.requested_code='A';x.advance=6;x.asset=big;x.x=4;x.y=16;
        m.record_glyph(0,p,0x02030568,x);m.record_glyph(0,p,0x02030568,x);
        RuleAtom r;r.y=14;r.width=224;r.colour=0x17;m.record_rule(0,p,0x02030568,r);
        auto t=m.capture(a.reader(),50);CHECK(t->alert() && t->alert()->text.glyphs.size()==1 && t->alert()->text.rules.size()==1);
        m.scroll(0,p,0x02030568,2);t=m.capture(a.reader(),51);
        CHECK(t->alert()->text.glyphs[0].y==14 && t->alert()->text.rules[0].y==12);
        for(int k=0;k<12;++k)m.scroll(0,p,0x02030568,2);t=m.capture(a.reader(),52); // y 14-24 = -10: the 11-px glyph still shows its last row
        CHECK(t->alert()->text.glyphs.size()==1 && t->alert()->text.rules.empty());
        m.scroll(0,p,0x02030568,1);t=m.capture(a.reader(),53);CHECK(t->alert()->text.glyphs.empty());
        Fixture b;Model n;b.window(0,0,0x02030568);b.put(p+4,4);b.put(window_list+6,28,1);b.put(window_list+7,5,1);CHECK(!n.capture(b.reader(),55)->alert()); // closing
    }
    // Rich menu labels: colour codes, column stops and icons (the dungeon team list) are drawn from the journal; other codes are not.
    CHECK(rich_label_code("[CR]x")==4 && rich_label_code("[CS:Y]aa")==6 && rich_label_code("[CLUM_SET:80][M:H7]")==13
        && rich_label_code("[M:H7]")==6 && rich_label_code("[CLUM_SET:]")==0 && rich_label_code("[CLUM_SET:8x]")==0
        && rich_label_code("[M:H7")==0 && rich_label_code("[K]")==0 && rich_label_code("[M:ABCDE]")==0);
    CHECK(glyph_utf8('A')=="A" && glyph_utf8(0xE9)=="\u00e9" && glyph_utf8(0x85)=="\u2026" && glyph_utf8(0xBD)=="\u2642"
        && glyph_utf8(0xBE)=="\u2640" && glyph_utf8(0x81A8)=="\u2192" && glyph_utf8(0x81)=="?" && glyph_utf8(0x8140)=="?");
    // A CPU clear/redraw is not a GPU transfer. Preserve the previous commit until a new full copy completes.
    Fixture t;Model transfers;t.window(0,0);const uint32_t w=window_list,buffer=0x02110000,dest=0x06000000;
    t.put(w+6,2,1);t.put(w+7,2,1);t.put(w+0x14,buffer);t.put(w+0x18,dest);t.put(w+0x1C,256);
    auto pending=[&](uint32_t src,uint32_t dst,uint32_t len){t.put(w+0x24,src);t.put(w+0x28,dst);t.put(w+0x2C,len);};
    std::vector<uint8_t> video_bytes(0x20000);
    Read video=[&](uint32_t a,uint8_t* p,size_t n){if(n>video_bytes.size() || a<dest || a>dest+video_bytes.size()-n)return false;
        std::copy_n(video_bytes.data()+a-dest,n,p);return true;};
    transfers.clear_text(0,0x02100000,0x0202B8BC);transfers.record_glyph(0,0x02100000,0x0202B8BC,g);
    pending(buffer,dest,256);t.put(buffer,23,1);video_bytes[0]=23;
    CHECK(transfers.transfer(t.reader(),video,buffer,dest,256));s=transfers.capture(t.reader(),34,video);
    CHECK(s->windows[0].raster_current && s->windows[0].transferred->text.glyphs.size()==1);
    auto committed=s->windows[0].transferred;
    transfers.begin_clear(0);transfers.clear_text(0,0x02100000,0x0202B8BC);t.put(buffer,0,1);
    s=transfers.capture(t.reader(),35,video);
    CHECK(s->windows[0].text.glyphs.empty() && s->windows[0].transferred==committed && s->windows[0].raster_current);
    auto image=std::make_shared<IconAsset>();image->width=1;image->height=1;image->pixels={9};
    IconAtom icon;icon.advance=1;icon.asset=image;
    transfers.record_icon(0,0x02100000,0x0202B8BC,icon);transfers.record_glyph(0,0x02100000,0x0202B8BC,g);
    s=transfers.capture(t.reader(),36,video);CHECK(s->windows[0].text.icons[0].ordinal==0 && s->windows[0].text.glyphs[0].ordinal==1);
    CHECK(s->windows[0].transferred==committed);video_bytes[0]=0; // Complete the next actual copy.
    CHECK(transfers.transfer(t.reader(),video,buffer,dest,256));s=transfers.capture(t.reader(),37,video);
    CHECK(s->windows[0].transferred->serial>committed->serial && s->windows[0].transferred->text.icons.size()==1);
    CHECK(committed->tiles[0]==23 && committed->text.glyphs.size()==1); // Immutable old snapshot.
    video_bytes[5]=1;s=transfers.capture(t.reader(),38,video);CHECK(!s->windows[0].raster_current);video_bytes[5]=0;
    t.put(w+0x18,dest+256);s=transfers.capture(t.reader(),39,video);CHECK(!s->windows[0].raster_current);t.put(w+0x18,dest);
    // Partial copies and source/VRAM disagreement must revoke the previous full-image claim.
    pending(buffer,dest,128);CHECK(!transfers.transfer(t.reader(),video,buffer,dest,128));
    s=transfers.capture(t.reader(),40,video);CHECK(!s->windows[0].transferred);
    pending(buffer,dest,256);video_bytes[0]=1;CHECK(!transfers.transfer(t.reader(),video,buffer,dest,256));video_bytes[0]=0;
    CHECK(transfers.transfer(t.reader(),video,buffer,dest,256));
    t.put(w+8,1,1);t.put(w+0x18,0x06200000);pending(buffer,0x06200000,256);
    Read subvideo=[&](uint32_t a,uint8_t* p,size_t n){return a>=0x06200000 ? video(a-0x00200000,p,n) : false;};
    CHECK(transfers.transfer(t.reader(),subvideo,buffer,0x06200000,256));s=transfers.capture(t.reader(),41,subvideo);
    CHECK(s->windows[0].transferred->screen==1 && s->windows[0].raster_current);
    t.window(1,1);const uint32_t alias=window_list+window_stride;
    t.put(alias+0x24,buffer);t.put(alias+0x28,0x06200000);t.put(alias+0x2C,256);
    CHECK(!transfers.transfer(t.reader(),subvideo,buffer,0x06200000,256));
    s=transfers.capture(t.reader(),42,subvideo);CHECK(!s->windows[0].transferred); // Ambiguous alias fails closed.
    t.put(alias+0xB6,0,1);CHECK(transfers.transfer(t.reader(),subvideo,buffer,0x06200000,256));
    transfers.invalidate(0);
    s=transfers.capture(t.reader(),41,video);CHECK(!s->windows[0].transferred);
    for(auto [w,h]:{std::pair{640,360},std::pair{1280,720},std::pair{3840,2160}}){auto p=panel(w,h,2);CHECK(p.x>=0&&p.y>=0&&p.x+p.width<=w&&p.y+p.height<=h);}
    std::cout<<"native UI identity, bounds, input priority/replay tests passed\n";
}
