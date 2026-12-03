#pragma once
#include "native_ui_model.hpp"
struct NtrCpu;
namespace ntr { class Runtime; struct FramePresentation; }
namespace eos::native_ui {
void lifecycle_new(NtrCpu* cpu);
void lifecycle_slot(int slot);
void lifecycle_clear(int slot);
void lifecycle_reset();
void glyph_completed(NtrCpu* cpu,const uint32_t* entry);
void clear_completed(NtrCpu* cpu,const uint32_t* entry);
bool claimed_window(NtrCpu* cpu,int slot); // windows the port draws itself (supported mode): original graphics suppressed
bool suppress_text_map(NtrCpu* cpu,int slot);
void set_suppression(bool on);
// Screen-1 (engine B) talk boxes may be claimed (changes guest memory: cursor skipped, map copies; off while replaying an older bug dump).
void set_sub_screen(bool on);
void set_ghost_fix(bool on); // a window drawn by the game and native again gets its map rectangle listed (no ghost text); off for old dumps (behaviours.txt "ghosts")
void set_panel_menus(bool on); // claim the options menus and the Sky Jukebox windows (journal_panel); off for dumps from before
void set_more_menus(bool on); // claim team selection menus and partial menus, keep a list while reprinted; off for dumps from before
void set_advanced_menus(bool on); // claim advanced menus (0x0202C058); off while replaying a bug dump from before them
// Window classes the port may claim (debugging, F1 > Debug: one class back to the original at a time). The frontend draws a class
// only while its bit is set, so claim and native draw stay together (a claimed window with no native draw vanishes).
namespace part {
enum : uint32_t {
    Menus = 1u << 0, RichMenus = 1u << 1, Advanced = 1u << 2, Collection = 1u << 3, Bag = 1u << 4, Moves = 1u << 5,
    Dialogue = 1u << 6, Portrait = 1u << 7, TextBoxes = 1u << 8, Alert = 1u << 9,
    All = (1u << 10) - 1,
};
}
void set_parts(uint32_t mask);
// During a redraw the frontend requested (claimed classes changed while windows are open): a claimed window's zeroed rectangle is
// also registered for the copy to the BG map object, as the game's writer does, so the original cells already on screen go.
void set_redraw(bool on);
void text_map_completed(NtrCpu* cpu,const uint32_t* entry);
void sub_map_copy_begin(NtrCpu* cpu); // screen-1 windows: hide claimed ones in VRAM (EU 0x0202917C before)
void sub_map_copied(NtrCpu* cpu,const uint32_t* entry); // (EU 0x0200B340 after)
void window_created(NtrCpu* cpu,const uint32_t* entry);
void icon_completed(NtrCpu* cpu,const uint32_t* entry);
void rule_completed(NtrCpu* cpu,const uint32_t* entry); // alert box separator line (EU 02026034)
void bar_completed(NtrCpu* cpu,const uint32_t* entry);  // the [BAR] text tag's line (EU 02026354): r0 = text context
void scroll_completed(NtrCpu* cpu,const uint32_t* entry,int rows); // window pixel scroll up by `rows` (EU ITCM 01FF9128 = 1, 01FF929C = 2)
void transfer_completed(NtrCpu* cpu,const uint32_t* entry);
std::optional<Key> current_key(NtrCpu* cpu,int slot);
void draw_reset();
void draw_capture_begin(ntr::Runtime& runtime,uint64_t frame);
void draw_capture_window(Window& window);
void draw_capture_end();
void draw_queue_begin(NtrCpu* cpu);
void draw_queue_reset(NtrCpu* cpu);
void draw_pair_copied(NtrCpu* cpu);
void draw_submit(NtrCpu* cpu);
bool suppress_draw_pass(NtrCpu* cpu);
bool suppress_cursor(NtrCpu* cpu);
void draw_cursor_begin(NtrCpu* cpu);
void draw_cursor_end(NtrCpu* cpu,const uint32_t* entry);
void draw_switch_begin(NtrCpu* cpu);
void draw_switch_end(NtrCpu* cpu,const uint32_t* entry);
void draw_animation_begin(NtrCpu* cpu);
void draw_animation_end(NtrCpu* cpu,const uint32_t* entry);
void draw_gpu_allocate(NtrCpu* cpu);
void draw_texture_copied(NtrCpu* cpu);
void draw_texture_rendered(NtrCpu* cpu);
void draw_oam_begin(NtrCpu* cpu);
void draw_oam_object(NtrCpu* cpu);
void draw_oam_group_begin(NtrCpu* cpu);
void draw_oam_grouped(NtrCpu* cpu);
void draw_oam_transfer(NtrCpu* cpu,const uint32_t* entry);
void draw_oam_completed(NtrCpu* cpu,const uint32_t* entry);
std::shared_ptr<const Snapshot> capture(ntr::Runtime& runtime, uint64_t frame, const ntr::FramePresentation* rendered = nullptr);
}
