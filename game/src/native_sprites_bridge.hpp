#pragma once
#include "ntr/runtime.hpp"
namespace eos::sprites {
void configure(ntr::Runtime&,bool shadow,bool supported,bool draw); // draw: supported and not switched back (F1 > Debug)
void reset();
void shutdown();
void ground_camera(NtrCpu*,uint32_t map_render,int x,int y);
void animation_begin(NtrCpu*);
void animation_end(NtrCpu*,const uint32_t*);
void fragment_begin(NtrCpu*);
void fragment_end(NtrCpu*,const uint32_t*);
void palette_published(NtrCpu*,const uint32_t*);
void palette_completed(NtrCpu*,const uint32_t*);
void wan_resolved(NtrCpu*,const uint32_t*);
void tile_resolved(NtrCpu*,const uint32_t*);
void object(NtrCpu*);
// The next ungrouped object this guest context adds (AddSimpleObjToOam) is at screen x/y: its native copy is drawn there, past
// the x OAM can hold (shadows in a wide picture's sides). parked: the game's copy was moved below the screen (OAM y 192).
void simple_object(NtrCpu*,int x,int y,bool parked);
void grouping(NtrCpu*);
void grouped(NtrCpu*);
void transfer(NtrCpu*,const uint32_t*);
}
