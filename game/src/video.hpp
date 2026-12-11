// OpenGL presentation of the DS screens: owns the window's GL context (which melonDS's GL renderers also draw with)
// and scales the two screens into the window.
#pragma once

#include <string>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <vector>

#include "ntr/runtime.hpp"

struct SDL_Surface;
struct SDL_Window;

namespace video {

// How the screen images are filtered when scaled to the window.
enum class Filter {
    Nearest,  // hard pixel edges, uneven at non-integer sizes
    Linear,   // smooth (soft at large magnification)
    Sharp,    // sharp bilinear: integer-scaled pixels with a one-pixel blend at the edges
};
const char* filter_name(Filter f);

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;  // in window pixels, origin at the top left
    bool contains(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// Where the two screens go on the window.
enum class Layout {
    Single,      // one screen fills the window; the other is an optional picture-in-picture
    MainSide,    // the main screen at the left edge; the other fills the width that is left, on the right
    Stacked,     // one above the other, as on the console
    SideBySide,  // next to each other, the same size
    Windows,     // the main screen fills the window; the other one fills a second window
};
const char* layout_name(Layout l);

// Where the smaller screen sits vertically in the MainSide layout.
enum class Align { Top, Middle, Bottom };
const char* align_name(Align a);

struct LayoutSettings {
    Layout layout = Layout::Single;
    bool swap = false;           // Single/MainSide: the bottom screen is the main one. Others: the bottom screen first.
    bool second_screen = false;  // Single: show the other screen as a picture-in-picture (off: one screen at all times)
    float pip_size = 0.3f;       // picture-in-picture height, as a fraction of the window height
    float pip_opacity = 1.0f;
    bool dungeon_inset = false;  // Single: keep the picture-in-picture in dungeons (its top screen is only the help text)
    bool pip_in_margin = true;   // Single: with room beside the main screen, the picture-in-picture goes there
    bool fill_bars = true;       // Single: the bars beside/above the main screen show a dim, blurred copy of it instead of black
    bool auto_main = true;       // Single: the main screen follows the content; a blank screen is hidden (see track())
    Align side_align = Align::Bottom;  // MainSide: the side screen's vertical position
};

// The port's own drawing over the main view (the dungeon team list): flat bars, and regions cut out of a DS screen.
struct OverlayItem {
    enum Kind { Bar, Region } kind = Bar;
    Rect dst;             // window pixels
    float r = 0, g = 0, b = 0;  // Bar: colour
    int screen = 0;       // Region: the DS screen cut from, and the piece of it in DS pixels
    Rect src;
};

// One DS screen's place on the window.
struct ScreenView {
    int screen = 0;  // 0 = top, 1 = bottom
    Rect rect;
    float opacity = 1;
    bool framed = false;  // drawn with a border (the picture-in-picture)
    float crop = 0;       // the part of the screen's picture left out on each side (show=both: the top one as wide as the bottom one)
};

class FlipPresenter;

class Presenter {
public:
    Presenter();
    ~Presenter();

    // Creates the GL context (4.3 core if available, else 3.3 core) on `window` and loads its functions. On Windows,
    // frames are shown through a DXGI flip-model swapchain when the driver allows it (unless `allow_flip_model` is
    // false), else with an ordinary GL swap.
    bool init(SDL_Window* window, bool allow_flip_model = true);
    // Destroys the context (before the window goes).
    void shutdown();

    bool has_compute() const { return gl43_; }
    bool flip_model() const { return flip_ != nullptr; }

    // Widescreen: the top screen is (256 + 2 * extra) pixels wide (0 = 4:3), like the renderer's output texture, in
    // which the bottom screen is in the middle. Takes effect with the next layout().
    // `both`: the bottom screen's picture is wide too (the 2D engines draw past the DS screen's sides), not centred.
    void set_wide(int extra, bool both = false) { wide_extra_ = extra, wide_both_ = both && extra > 0; }
    // Where the ground map in view ends (DS screen pixels: its left and right edge). Past those edges a wide picture is black.
    void set_map_edges(bool on, int screen, float left, float right) {
        edges_on_ = on, edges_screen_ = screen, edges_[0] = left, edges_[1] = right;
    }
    int wide_extra() const { return wide_extra_; }
    // Lays the screens out for the window's current size.
    void layout(int window_px_w, int window_px_h, const LayoutSettings& settings);
    // Single layout with auto_main: looks at the frame (every 6th present) for a screen that has gone blank (a story
    // scene or the quiz leaves one black) and relays out when that has lasted a moment: the screen with content becomes
    // the main one, and the picture-in-picture only shows while both have content. Returns true if the layout changed.
    bool track(const ntr::Frame* frame);
    // The offscreen driver made a new surface for a new window size (third_party/CMakeLists.txt): draw to that one. Does
    // nothing with other drivers. The thread that presents.
    void surface_changed();
    bool screen_blank(int screen) const { return blank_[screen]; }
    bool dungeon() const { return dungeon_; }
    // The game is in a dungeon: the picture-in-picture is hidden unless LayoutSettings::dungeon_inset. Relays out.
    void set_dungeon(bool on) {
        if (on == dungeon_) return;
        dungeon_ = on;
        if (layout_w_) layout(layout_w_, layout_h_, layout_settings_);
    }

    // Single layout: a scene layout (scene_layout.hpp) fixes the shown screen: 0 = top, 1 = bottom, -1 = automatic. No
    // picture-in-picture then (the other screen's windows are drawn natively over this one). Top gives way to a bottom
    // screen in use while the top is blank. Relays out.
    void set_forced_main(int physical) {
        if (physical == forced_main_) return;
        forced_main_ = physical;
        if (layout_w_) layout(layout_w_, layout_h_, layout_settings_);
    }
    int forced_main() const { return forced_main_; }
    // Single layout: a scene layout's show=both. Both screens are stacked as on the DS (top above bottom) while both are in use;
    // while one is blank (or the top shows a Controls chart) only the other is shown. Changes between one and two screens glide
    // (step_glide) instead of jumping: like a camera pulling back to show the picture above, and moving in again. Relays out.
    void set_scene_both(bool on) {
        if (on == both_) return;
        both_ = on;
        if (layout_w_) layout(layout_w_, layout_h_, layout_settings_);
    }
    bool scene_stacked() const { return stacked_now_; }
    // The stacked pair's width at its target place, 0 while not stacked (also in the Stacked window layout).
    float stacked_full_width() const { return full_w_; }
    bool pair_stacked() const { return full_w_ > 0; }
    // The stacked pair's width (where a glide ends), 0 while not stacked.
    float stacked_width() const { return full_w_ > 0 ? to_[0].rect.w : 0; }
    // One screen of the pair as drawn now (mid-glide too: the two move as one); only while stacked.
    const Rect& stacked_rect() const { return views_[0].rect; }
    // Stacked pair: its left edge, to make room for a talk box beside it; negative = centred. Glides. Relays out.
    void set_scene_aside(float x) {
        if (x == aside_x_) return;
        aside_x_ = x;
        if (layout_w_) layout(layout_w_, layout_h_, layout_settings_);
    }
    // Advances a running glide by `seconds` (called once per emulated frame).
    void step_glide(float seconds);
    // Physical screens (bit 0 = top) that show one of the game's Controls charts: never worth switching to when the other screen
    // goes blank (a map load shows black on the action screen; GOALS: the charts are never shown). Relays out on a change.
    int chart_screens() const { return chart_screens_; }
    void set_chart_screens(int mask) {
        if (mask == chart_screens_) return;
        chart_screens_ = mask;
        if (layout_w_) layout(layout_w_, layout_h_, layout_settings_);
    }
    // The physical screen of the main view (0 = top), or -1 before the first layout.
    int main_screen() const { return view_count_ ? views_[0].screen : -1; }

    // The Windows layout: the other screen is shown in a window of its own (opened and closed by the frontend, which
    // owns it), drawn and shown with every frame that present() shows. It has no menu or screenshots.
    bool open_second(SDL_Window* window, bool allow_flip_model = true);
    void close_second();
    bool has_second() const { return window2_ != nullptr; }
    void layout_second(int window_px_w, int window_px_h, const LayoutSettings& settings);
    // The screen under a position in the second window (see screen_at).
    int screen_at_second(float px, float py, float* local_x, float* local_y) const;
    // Set the overlay items for the next frames' draw (kept until replaced; empty clears).
    void set_items(std::vector<OverlayItem> items) { items_ = std::move(items); }
    const Rect& main_rect() const { return views_[0].rect; }
    // The rectangle showing physical screen 0 (top) or 1 (bottom); null when that screen is not visible.
    const Rect* rect_of_screen(int physical) const {
        for (int i = 0; i < view_count_; i++) if (views_[i].screen == physical && !views_[i].framed) return &views_[i].rect;
        return nullptr;
    }
    // Where that screen is going to be when a running glide ends (nullptr: not shown then).
    const Rect* target_rect_of_screen(int physical) const {
        if (!glide_on_) return rect_of_screen(physical);
        for (int i = 0; i < to_count_; i++) if (to_[i].screen == physical && !to_[i].framed) return &to_[i].rect;
        return nullptr;
    }
    // The window size of the last layout() (pixels).
    int layout_width() const { return layout_w_; }
    int layout_height() const { return layout_h_; }
    // The gamepad's stylus cursor: drawn over the bottom screen wherever the layout puts it (DS pixels, x 0-255, y 0-191).
    void set_stylus(bool visible, float x, float y, bool pressed) {
        stylus_on_ = visible, stylus_x_ = x, stylus_y_ = y, stylus_down_ = pressed;
    }
    // The visible screens in drawing order (later ones are on top).
    int view_count() const { return view_count_; }
    const ScreenView& view(int i) const { return views_[i]; }
    // The screen drawn at a window position (topmost), or -1. Sets `local` to the position on that screen in DS pixels.
    int screen_at(float px, float py, float* local_x, float* local_y) const;
    // The tallest screen on the window, in pixels (what the internal resolution should cover).
    float largest_screen_height() const;

    // Draws a frame (or black if `frame` is null) to the back buffer, and leaves it bound for drawing over.
    void draw(const ntr::Frame* frame, Filter filter);
    // Shows the back buffer. With `screenshot`, first saves it as a PNG.
    void swap(const char* screenshot = nullptr);
    // Display-rate presentation (vsync): swap() shows frames in step with the display's refresh, and
    // wait_for_refresh() returns when the display can take the next frame, so that the frame drawn after it is shown
    // at the following refresh. Off: frames show at once and the frontend paces them.
    void set_vsync(bool on);
    bool vsync() const { return vsync_; }
    // Without vsync, frames are shown at the moment they are presented, tearing allowed (variable refresh rate
    // displays). Needs a swapchain or driver that can; see tearing_supported().
    void set_tearing(bool on) { tearing_ = on; }
    bool tearing_supported() const;
    void wait_for_refresh();
    // The refresh rate of the display the window is on (Hz), or 0 if unknown.
    float refresh_rate() const;
    // A picture shown over part of the top screen, in place of what the game draws there (the Wii cutscenes): `rgb` is w * h * 3
    // bytes, and it covers the DS pixels `ds` of the 256 x 192 screen. It is uploaded when `serial` differs from the last
    // call's. The context must be current (the thread that presents).
    void set_picture(const std::uint8_t* rgb, int w, int h, std::uint64_t serial, const Rect& ds);
    void clear_picture() { picture_on_ = false; }
    const std::string& gpu_name() const { return gpu_name_; }
    unsigned take_gl_error();  // (logging) the oldest OpenGL error since the last call, 0 for none
    // Drawn over every frame that present() shows (the settings menu), before it is saved or swapped in.
    std::function<void()> overlay;
    void present(const ntr::Frame* frame, Filter filter, const char* screenshot = nullptr) {
        gpu_begin();
        track(frame);
        draw(frame, filter);
        if (overlay) overlay();
        gpu_end();
        swap(screenshot);
        if (window2_) show_second(frame, filter, screenshot);
    }

    // Testing (--perf-log, --frame-hash). The hash of what was swapped in since the last call (every present adds to it);
    // it covers the whole window, so it only matches between runs with the same window size and settings.
    void hash_pictures(bool on) { hash_pictures_ = on; }
    std::uint64_t take_picture_hash() {
        const std::uint64_t h = picture_hash_;
        picture_hash_ = 0;
        return h;
    }
    // Testing (EOS_HASH_REFERENCE): keeps the last hashed picture so that one differing from a reference run can be saved.
    void keep_picture(bool on) { keep_picture_ = on; }
    bool save_kept_picture(const char* path);
    // Testing: exact common DS area of both completed GL screens, before host scaling/UI/map-edge framing.
    // Only the 1x GL fixture is supported; false means missing evidence, never a matching zero hash.
    bool ds_centre_hashes(const ntr::Frame& frame, std::uint64_t (&hashes)[2]);
    // The GPU time of present()'s drawing, from timer queries read a few presents late so that nothing stalls. Each
    // present has a serial (1, 2, ...; present_serial() is the last one begun); poll_gpu_time() gives the finished ones in
    // order, and not at all where the driver has no timer queries.
    void gpu_timing(bool on) { gpu_timing_ = on; }
    std::uint64_t present_serial() const { return serial_; }
    bool poll_gpu_time(std::uint64_t& serial, double& ms);

private:
    std::string gpu_name_;
    SDL_Surface* read_back(unsigned target, int width, int height);  // the pixels of a framebuffer, top row first
    void save_png(const char* path, unsigned target, int width, int height);
    void gpu_begin();
    void gpu_end();
    void draw_views(unsigned target, int width, int height, const ScreenView* views, int count, const ntr::Frame* frame,
                    Filter filter);
    void show_second(const ntr::Frame* frame, Filter filter, const char* screenshot);
    void draw_stylus();
    void compute_layout(int w, int h, const LayoutSettings& s);
    void apply_glide();
    void draw_seam(const ScreenView* views, int count, int width, int height, const ntr::Frame* frame);
    void draw_items(const ntr::Frame* frame);
    void draw_picture(const Rect& r, float opacity, Filter filter, int width, int height, const ntr::Frame* frame);

    SDL_Window* window_ = nullptr;
    void* context_ = nullptr;  // SDL_GLContext
    std::unique_ptr<FlipPresenter> flip_;
    unsigned target_ = 0;      // the framebuffer this frame is drawn into (0 = the window's own)
    bool gl43_ = false;
    bool vsync_ = false;
    bool tearing_ = false;
    unsigned program_ = 0, vbo_ = 0, vao_ = 0, soft_tex_ = 0;
    unsigned picture_tex_ = 0;  // set_picture's picture (a one-layer array texture, as the screens' shader reads)
    int picture_w_ = 0, picture_h_ = 0;
    std::uint64_t picture_serial_ = ~std::uint64_t(0);
    bool picture_on_ = false;
    Rect picture_ds_;
    int wide_extra_ = 0;
    bool wide_both_ = false;
    bool wide_view(int screen) const { return wide_extra_ > 0 && (screen == 0 || wide_both_); }  // a screen whose view spans the wide picture
    // track(): a 2 x (128 x 96) probe target, the debounced and the pending blank states, and the last layout() call.
    unsigned probe_fbo_ = 0, probe_tex_ = 0;
    unsigned centre_fbo_ = 0;  // EOS_WORLD_CENTRE_TRACE readback, separate from the automatic screen-choice probe
    bool blank_[2] = {false, false}, pending_blank_[2] = {false, false};
    int forced_main_ = -1;
    int chart_screens_ = 0;
    int pending_count_[2] = {0, 0};
    unsigned track_tick_ = 0;
    bool dungeon_ = false;
    std::vector<OverlayItem> items_;
    int u_uv_y_ = -1;
    bool stylus_on_ = false, stylus_down_ = false;
    float stylus_x_ = 0, stylus_y_ = 0;
    bool fill_bars_ = false, in_fill_ = false;
    unsigned fill_fbo_ = 0, fill_tex_ = 0;
    int layout_w_ = 0, layout_h_ = 0;
    LayoutSettings layout_settings_;
    int u_uv_x_ = -1;
    int u_dest_ = -1, u_layer_ = -1, u_sharp_ = -1, u_out_size_ = -1, u_tex_ = -1, u_opacity_ = -1, u_edges_ = -1, u_span_ = -1, u_fade_ = -1, u_fade_on_ = -1;
    bool edges_on_ = false;
    int edges_screen_ = 0, u_soft_ = -1;
    float edges_[2] = {};
    int width_ = 0, height_ = 0;
    ScreenView views_[2];
    int view_count_ = 0;
    // show=both (set_scene_both): stacked now; a glide from the views shown when it began (from_) to the layout's (to_).
    bool both_ = false, stacked_now_ = false, glide_on_ = false;
    float glide_t_ = 1;
    float full_w_ = 0;
    float aside_x_ = -1, aside_now_ = -1;  // set_scene_aside; the one applied by the last layout
    ScreenView from_[2], to_[2];
    int from_count_ = 0, to_count_ = 0;
    int from_extra_ = 0;  // wide_extra_ when from_ was taken (a glide keeps the picture's scale when the width changes)
    SDL_Window* window2_ = nullptr;  // the second window (Windows layout)
    std::unique_ptr<FlipPresenter> flip2_;
    int width2_ = 0, height2_ = 0;
    ScreenView view2_;
    bool hash_pictures_ = false, gpu_timing_ = false, gpu_active_ = false;
    std::uint64_t picture_hash_ = 0, serial_ = 0;
    bool keep_picture_ = false;
    SDL_Surface* kept_picture_ = nullptr;
    struct GpuQuery {
        unsigned id = 0;
        std::uint64_t serial = 0;
    };
    std::deque<GpuQuery> gpu_pending_;  // begun and ended, not yet read
    std::vector<unsigned> gpu_free_;    // query objects not in use
};

}  // namespace video
