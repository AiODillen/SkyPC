#include "native_ui_draw.hpp"
#include <cstdlib>
#include <iostream>
#define CHECK(x) do {if(!(x)){std::cerr<<__LINE__<<": "<<#x<<'\n';std::abort();}}while(0)
using namespace eos::native_ui;
int main() {
    Key a{1,2,3,0,4},b=a;b.generation++;
    DrawTracker t;std::array<uint8_t,128> pair{};pair[0]=7;pair[64]=9;
    std::array<uint8_t,64> part{};part[0]=7;
    t.begin_build();CHECK(t.bind(6,a,pair));CHECK(t.pair_owner(6)==a);
    CHECK(t.submit(6,0,a,part));CHECK(!t.submit(6,0,b,part));
    part[0]=8;CHECK(!t.submit(6,0,a,part));part[0]=9;CHECK(t.submit(6,1,a,part));
    auto saved=t.evidence(a);CHECK(saved.passes.size()==2 && saved.passes[0].pair==6 && saved.passes[1].part==1);
    t.end_frame();CHECK(t.evidence(a).passes.empty());CHECK(t.submit(6,1,a,part)); // Queue reused, same copied owner.
    t.begin_build();CHECK(!t.submit(6,1,a,part));CHECK(saved.passes[0].descriptor[0]==7);
    CHECK(t.bind(0,a,pair));CHECK(!t.bind(0,b,pair));CHECK(!t.pair_owner(0));CHECK(!t.bind(0,a,pair));CHECK(!t.pair_owner(0));
    CHECK(!t.bind(20,a,pair));CHECK(!t.submit(0,2,a,part));
    std::array<uint8_t,40> texture{};texture[0]=3;texture[39]=31;
    t.clear_gpu(0);t.queued(7,0x02100000,a,texture);CHECK(t.gpu_owner(7)==a);
    CHECK(!t.rendered(7,0x02100000,b,texture));CHECK(!t.rendered(7,0x02100034,a,texture));
    auto altered=texture;altered[8]=1;CHECK(!t.rendered(7,0x02100000,a,altered));
    CHECK(t.rendered(7,0x02100000,a,texture));CHECK(t.evidence(a).cursor_rendered==1);
    t.clear_gpu(7);CHECK(!t.rendered(7,0x02100000,a,texture));
    t.queued(7,0x02100000,a,texture);t.clear_gpu(0);CHECK(!t.gpu_owner(7)); // New queue generation.
    t.cursor(a,texture);t.display(a);t.oam(a);CHECK(t.evidence(a).cursor_calls==1 && t.evidence(a).cursor_oam==1);
    t.reset();CHECK(t.evidence(a).passes.empty() && !t.pair_owner(0));
    OamTracker oam;OamAttributes attrs{1,2,3,4,5,6},other{7,8,9,10,11,12};
    oam.object(100,0,a,attrs);oam.object(100,1,b,other);oam.begin_group(100);
    oam.group(100,0,5,attrs);oam.group(100,1,2,other);
    std::vector<OamAttributes> hardware(8);hardware[5]=attrs;hardware[2]=other;
    oam.commit(100,128,hardware);CHECK(oam.evidence(a).size()==1 && oam.evidence(a)[0].index==133);
    CHECK(oam.evidence(b).size()==1 && oam.evidence(b)[0].index==130);
    auto retained=oam.evidence(a);hardware[5][0]++;oam.commit(100,128,hardware);
    CHECK(oam.evidence(a).empty() && retained[0].attributes==attrs); // Changed final hardware bytes revoke attribution.
    oam.object(100,0,{},attrs);oam.begin_group(100);oam.group(100,0,5,attrs);hardware[5]=attrs;
    oam.commit(100,128,hardware);CHECK(oam.evidence(a).empty() && oam.evidence(b).empty());
    oam.object(100,0,a,attrs);oam.begin_group(100);oam.group(100,0,5,other);
    hardware[5]=other;oam.commit(100,0,hardware);CHECK(oam.evidence(a).empty());
    oam.begin_group(100);oam.group(100,0,5,attrs);hardware[5]=attrs;oam.commit(100,0,hardware);
    CHECK(oam.evidence(a).size()==1 && oam.evidence(a)[0].index==5);
    oam.commit(999,0,hardware);CHECK(oam.evidence(a).empty()); // Unknown copy replaces ownership.
    oam.reset();CHECK(oam.evidence(a).empty());
    DrawScopes scopes;CHECK(scopes.push(1,{1,100,a}));CHECK(scopes.top(1,1)->owner==a);
    CHECK(scopes.push(2,{1,200,b}));CHECK(scopes.top(1,1)->owner==a && scopes.top(2,1)->owner==b);
    CHECK(scopes.push(1,{2,300,{}}));CHECK(!scopes.top(1,1));CHECK(!scopes.top(1,2)->owner); // Unknown child masks ancestor.
    scopes.pop(1,2,300);CHECK(scopes.top(1,1)->owner==a);
    scopes.pop(1,1,999);CHECK(!scopes.top(1,1));CHECK(scopes.top(2,1)->owner==b); // Broken nesting fails closed per context.
    for(int i=0;i<16;++i)CHECK(scopes.push(3,{1,uint32_t(i),a}));
    CHECK(!scopes.push(3,{1,99,b}));CHECK(!scopes.top(3,1));
    scopes.pop(3,1,99);CHECK(scopes.top(3,1)->owner==a);
    for(int i=15;i>=0;--i)scopes.pop(3,1,uint32_t(i));
    CHECK(!scopes.top(3,1));
    for(int i=4;i<300;++i){CHECK(scopes.push(i,{1,1,a}));scopes.pop(i,1,1);} // Closed contexts do not exhaust the cap.
    scopes.reset();CHECK(!scopes.top(2,1));CHECK(!scopes.push(0,{1,1,a}));
    std::cout<<"draw copy identity, descriptors, stale GPU tags, scope masking/isolation/lifetime passed\n";
}
