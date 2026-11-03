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
void set_advanced_menus(bool on); // claim advanced menus (0x0202C058); off while replaying a bug dump from before them
void text_map_completed(NtrCpu* cpu,const uint32_t* entry);
void sub_map_copy_begin(NtrCpu* cpu); // screen-1 windows: hide claimed ones in VRAM (EU 0x0202917C before)
void sub_map_copied(NtrCpu* cpu,const uint32_t* entry); // (EU 0x0200B340 after)
void window_created(NtrCpu* cpu,const uint32_t* entry);
void icon_completed(NtrCpu* cpu,const uint32_t* entry);
void rule_completed(NtrCpu* cpu,const uint32_t* entry); // alert box separator line (EU 02026034)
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
