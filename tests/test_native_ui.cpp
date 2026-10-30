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
int main() {
    Fixture f; Model model; f.window(0,0);
    auto s=model.capture(f.reader(),1); CHECK(s->target());CHECK(s->target()->rows[1].result==72);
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
    for(int i=0;i<2050;++i)model.record_glyph(0,0x02100000,0x0202B8BC,g);
    s=model.capture(f.reader(),32);CHECK(s->windows[0].text.unsupported && s->windows[0].text.glyphs.size()==2048);
    model.reset();s=model.capture(f.reader(),33);CHECK(s->windows[0].text.glyphs.empty());
    for(auto [w,h]:{std::pair{640,360},std::pair{1280,720},std::pair{3840,2160}}){auto p=panel(w,h,2);CHECK(p.x>=0&&p.y>=0&&p.x+p.width<=w&&p.y+p.height<=h);}
    std::cout<<"native UI identity, bounds, input priority/replay tests passed\n";
}
