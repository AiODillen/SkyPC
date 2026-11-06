#include "video.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

#include "ntr/hash.hpp"
#include "OpenGLSupport.h"  // melonDS: glad and the shader compile helper
#ifdef _WIN32
#include "flip_present.hpp"
#endif

namespace video {

namespace {

constexpr int kScreenW = 256, kScreenH = 192;

const char* kVS = R"(#version 140
uniform vec4 uDest;  // x0, y0, x1, y1 in clip space (y0 = top edge)
uniform vec2 uUvX;   // the part of the texture's width the screen shows
uniform vec2 uUvY;   // ... and of its height (0 to 1: all of it)
uniform float uLayer;
in vec2 vPos;        // unit quad, (0,0) = top left
out vec3 fTex;
void main() {
    gl_Position = vec4(mix(uDest.xy, uDest.zw, vPos), 0.0, 1.0);
    fTex = vec3(mix(uUvX.x, uUvX.y, vPos.x), mix(uUvY.x, uUvY.y, vPos.y), uLayer);
}
)";

// Sharp bilinear (after Themaister's shader): magnify each texel by the largest integer factor that fits and blend
// only across the remaining fraction of an output pixel at texel edges. Needs the texture's filter set to linear.
const char* kFS = R"(#version 140
uniform sampler2DArray uTex;
uniform int uSharp;
uniform vec2 uOutSize;  // the screen's size on the window, in pixels
uniform float uOpacity;
uniform vec4 uEdges;  // the ground map's left/right edge and top (DS pixels), w: on (see Presenter::set_map_edges)
uniform vec2 uSpan;   // the DS x at the texture's left edge, and the DS pixels across it
uniform vec3 uExits[8];  // the map's screen transitions: side (0 left, 1 right), DS rows y0..y1
uniform int uExitCount;
uniform int uBox;     // 1: draw the picture's 4 x 4 DS pixel averages (into the quarter-size blur texture for uEdges)
uniform sampler2DArray uBlur;  // that texture (layer 0; its rows run bottom to top)
uniform int uSoft;    // the blurred bar fill: 1 = shrinking the picture (each pixel the average of its whole footprint), 2 = stretching
                      // the small copy into the bars (a tent filter over 1.6 of its texels, not the blocks of plain bilinear)
in vec3 fTex;
out vec4 oColor;
float hash(float n) { return fract(sin(n * 12.9898) * 43758.5453); }
vec3 fetch(vec2 ds) { return texture(uTex, vec3((ds.x - uSpan.x) / uSpan.y, ds.y / 192.0, fTex.z)).rgb; }
vec3 blur(vec2 ds) { return texture(uBlur, vec3((ds.x - uSpan.x) / uSpan.y, 1.0 - ds.y / 192.0, 0.0)).rgb; }
void main() {
    vec2 uv = fTex.xy;
    if (uBox != 0) {
        vec2 ds = vec2(uSpan.x + uv.x * uSpan.y, uv.y * 192.0);
        vec3 sum = vec3(0.0);
        for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) sum += fetch(ds + vec2(float(i) - 1.5, float(j) - 1.5));
        oColor = vec4(sum / 16.0, 1.0);
        return;
    }
    if (uEdges.w > 0.5) {
        // Past the map's edge: a soft blur of the picture, toned down and darkened outward: the end of the scene. Where the map has
        // a screen transition (an exit at that side, in whole 8-pixel rows), first a mosaic (blocks of 2, 4, then 8 pixels on a
        // grid from the edge and the map's top, like the DS mosaic of the game's transitions): the path dissolving into the next
        // screen. The edge steps by whole tiles: per 8-pixel row of the map it lies 0, 8 or 16 pixels further out (fixed per row:
        // it scrolls with the map).
        vec2 ds = vec2(uSpan.x + uv.x * uSpan.y, uv.y * 192.0);
        bool left = ds.x < uEdges.x;
        float edge = left ? uEdges.x : uEdges.y, out_ = left ? edge - ds.x : ds.x - edge;
        float row = floor((ds.y - uEdges.z) / 8.0);
        float o = out_ - floor(hash(row + (left ? 0.0 : 517.0)) * 3.0) * 8.0;
        if (o >= 0.0) {
            vec3 col = vec3(0.0);
            float mid = uEdges.z + (row + 0.5) * 8.0;
            bool exit_row = false;
            for (int i = 0; i < uExitCount; ++i)
                exit_row = exit_row || (uExits[i].x == (left ? 0.0 : 1.0) && mid >= uExits[i].y - 4.0 && mid <= uExits[i].z + 4.0);
            if (exit_row && o < 40.0) {
                float b = o < 8.0 ? 2.0 : o < 20.0 ? 4.0 : 8.0;
                vec2 cell = (floor(vec2(out_, ds.y - uEdges.z) / b) + 0.5) * b;
                vec2 c = vec2(left ? edge - cell.x : edge + cell.x, cell.y + uEdges.z);
                float q = b * 0.25;
                col = (fetch(c + vec2(-q, -q)) + fetch(c + vec2(q, -q)) + fetch(c + vec2(-q, q)) + fetch(c + vec2(q, q))) * 0.25;
            } else {
                float r = mix(3.0, 8.0, clamp((o - 40.0) / 120.0, 0.0, 1.0));
                for (int i = -1; i <= 1; ++i) for (int j = -1; j <= 1; ++j) col += blur(ds + vec2(float(i), float(j)) * r);
                col /= 9.0;
            }
            float t = clamp(o / 160.0, 0.0, 1.0);
            col = mix(vec3(dot(col, vec3(0.299, 0.587, 0.114))), col, 0.75) * (exit_row ? mix(0.85, 0.4, t) : mix(0.6, 0.35, t));
            oColor = vec4(col, uOpacity);
            return;
        }
    }
    if (uSoft != 0) {
        vec2 size = vec2(textureSize(uTex, 0).xy);
        vec2 r = max(fwidth(uv) * size * 0.5, vec2(uSoft == 2 ? 1.6 : 0.5));
        vec3 sum = vec3(0.0);
        float total = 0.0;
        for (int i = -2; i <= 2; ++i) for (int j = -2; j <= 2; ++j) {
            float w = (uSoft == 2 ? (3.0 - abs(float(i))) * (3.0 - abs(float(j))) : 1.0);
            sum += texture(uTex, vec3(uv + vec2(float(i), float(j)) * 0.5 * r / size, fTex.z)).rgb * w;
            total += w;
        }
        oColor = vec4(sum / total, uOpacity);
        return;
    }
    if (uSharp != 0) {
        vec2 size = vec2(textureSize(uTex, 0).xy);
        vec2 texel = uv * size;
        vec2 scale = max(floor(uOutSize / size), vec2(1.0));
        vec2 d = fract(texel) - 0.5;
        vec2 range = 0.5 - 0.5 / scale;
        uv = (floor(texel) + (d - clamp(d, -range, range)) * scale + 0.5) / size;
    }
    oColor = vec4(texture(uTex, vec3(uv, fTex.z)).rgb, uOpacity);
}
)";

}  // namespace

SDL_Surface* Presenter::read_back(unsigned target, int width, int height) {
    SDL_Surface* surf = SDL_CreateSurface(width, height, SDL_PIXELFORMAT_ABGR8888);
    if (!surf) return nullptr;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, target);
    glReadBuffer(target ? GL_COLOR_ATTACHMENT0 : GL_BACK);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glPixelStorei(GL_PACK_ROW_LENGTH, surf->pitch / 4);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, surf->pixels);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    SDL_FlipSurface(surf, SDL_FLIP_VERTICAL);  // GL rows run bottom-up
    return surf;
}

void Presenter::save_png(const char* path, unsigned target, int width, int height) {
    SDL_Surface* surf = read_back(target, width, height);
    if (!surf) return;
    if (!SDL_SavePNG(surf, path)) std::fprintf(stderr, "cannot save %s: %s\n", path, SDL_GetError());
    SDL_DestroySurface(surf);
}

bool Presenter::save_kept_picture(const char* path) {
    return kept_picture_ && SDL_SavePNG(kept_picture_, path);
}

bool Presenter::ds_centre_hashes(const ntr::Frame& frame, std::uint64_t (&hashes)[2]) {
    if (frame.top || !frame.gl_texture || frame.scale != 1) return false;
    GLint previous, alignment, row_length;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previous);
    glGetIntegerv(GL_PACK_ALIGNMENT, &alignment);
    glGetIntegerv(GL_PACK_ROW_LENGTH, &row_length);
    if (!centre_fbo_) glGenFramebuffers(1, &centre_fbo_);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, centre_fbo_);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    std::vector<std::uint8_t> pixels(kScreenW * kScreenH * 4);
    bool valid = true;
    for (int screen = 0; screen < 2; ++screen) {
        glFramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, frame.gl_texture, 0, screen);
        if (glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { valid = false; break; }
        glReadPixels(frame.wide_extra, 0, kScreenW, kScreenH, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        hashes[screen] = ntr::hash64(pixels.data(), pixels.size());
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, unsigned(previous));
    glPixelStorei(GL_PACK_ALIGNMENT, alignment);
    glPixelStorei(GL_PACK_ROW_LENGTH, row_length);
    return valid;
}

void Presenter::gpu_begin() {
    serial_++;
    if (!gpu_timing_ || gpu_active_ || !GLAD_GL_VERSION_3_3) return;
    GpuQuery q;
    q.serial = serial_;
    if (!gpu_free_.empty()) {
        q.id = gpu_free_.back();
        gpu_free_.pop_back();
    } else if (gpu_pending_.size() < 16) {
        glGenQueries(1, &q.id);
    } else {
        return;  // the results are not coming back: skip this one
    }
    glBeginQuery(GL_TIME_ELAPSED, q.id);
    gpu_pending_.push_back(q);
    gpu_active_ = true;
}

void Presenter::gpu_end() {
    if (!gpu_active_) return;
    glEndQuery(GL_TIME_ELAPSED);
    gpu_active_ = false;
}

bool Presenter::poll_gpu_time(std::uint64_t& serial, double& ms) {
    if (gpu_pending_.empty() || gpu_active_) return false;
    const GpuQuery q = gpu_pending_.front();
    GLint ready = 0;
    glGetQueryObjectiv(q.id, GL_QUERY_RESULT_AVAILABLE, &ready);
    if (!ready) return false;
    GLuint64 ns = 0;
    glGetQueryObjectui64v(q.id, GL_QUERY_RESULT, &ns);
    gpu_pending_.pop_front();
    gpu_free_.push_back(q.id);
    serial = q.serial;
    ms = double(ns) / 1e6;
    return true;
}

const char* layout_name(Layout l) {
    switch (l) {
    case Layout::Single: return "single screen";
    case Layout::MainSide: return "main + side";
    case Layout::Stacked: return "stacked";
    case Layout::SideBySide: return "side by side";
    case Layout::Windows: return "two windows";
    }
    return "?";
}

const char* align_name(Align a) {
    switch (a) {
    case Align::Top: return "top";
    case Align::Middle: return "middle";
    case Align::Bottom: return "bottom";
    }
    return "?";
}

const char* filter_name(Filter f) {
    switch (f) {
    case Filter::Nearest: return "nearest";
    case Filter::Linear: return "linear";
    case Filter::Sharp: return "sharp";
    }
    return "?";
}

#ifndef _WIN32
class FlipPresenter {};  // Windows only
#endif

Presenter::Presenter() = default;
Presenter::~Presenter() { shutdown(); }

bool Presenter::init(SDL_Window* window, bool allow_flip_model) {
    window_ = window;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#ifdef __APPLE__
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    // 4.3 adds the compute shaders melonDS's compute renderer needs; 3.3 is enough for everything else, including the menu.
    for (auto [major, minor] : {std::pair{4, 3}, std::pair{3, 3}}) {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, major);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, minor);
        if ((context_ = SDL_GL_CreateContext(window))) break;
    }
    if (!context_) {
        std::fprintf(stderr, "cannot create an OpenGL 3.3 context: %s\n", SDL_GetError());
        return false;
    }
    SDL_GL_MakeCurrent(window, static_cast<SDL_GLContext>(context_));
    if (!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(SDL_GL_GetProcAddress))) {
        std::fprintf(stderr, "cannot load the OpenGL functions\n");
        return false;
    }
    gl43_ = GLAD_GL_VERSION_4_3 != 0;
    SDL_GL_SetSwapInterval(0);  // the frontend paces frames to the DS refresh rate itself
    std::printf("OpenGL %s (%s)\n", reinterpret_cast<const char*>(glGetString(GL_VERSION)),
                reinterpret_cast<const char*>(glGetString(GL_RENDERER)));

    GLuint prog = 0;
    if (!melonDS::OpenGL::CompileVertexFragmentProgram(prog, kVS, kFS, "ScreenShader", {{"vPos", 0}}, {{"oColor", 0}}))
        return false;
    program_ = prog;
    u_dest_ = glGetUniformLocation(prog, "uDest");
    u_layer_ = glGetUniformLocation(prog, "uLayer");
    u_sharp_ = glGetUniformLocation(prog, "uSharp");
    u_out_size_ = glGetUniformLocation(prog, "uOutSize");
    u_tex_ = glGetUniformLocation(prog, "uTex");
    u_opacity_ = glGetUniformLocation(prog, "uOpacity");
    u_uv_x_ = glGetUniformLocation(prog, "uUvX");
    u_uv_y_ = glGetUniformLocation(prog, "uUvY");
    u_edges_ = glGetUniformLocation(prog, "uEdges");
    u_span_ = glGetUniformLocation(prog, "uSpan");
    u_box_ = glGetUniformLocation(prog, "uBox");
    u_soft_ = glGetUniformLocation(prog, "uSoft");
    u_exits_ = glGetUniformLocation(prog, "uExits");
    u_exit_count_ = glGetUniformLocation(prog, "uExitCount");
    u_blur_ = glGetUniformLocation(prog, "uBlur");

    const float quad[] = {0, 0, 1, 0, 0, 1, 1, 1};  // triangle strip
    GLuint b, a, t;
    glGenBuffers(1, &b);
    glBindBuffer(GL_ARRAY_BUFFER, b);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
    glGenVertexArrays(1, &a);
    glBindVertexArray(a);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    vbo_ = b;
    vao_ = a;

    // The software renderer's two screens are uploaded into the same kind of array texture the GL renderers output.
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D_ARRAY, t);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, kScreenW, kScreenH, 2, 0, GL_BGRA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    soft_tex_ = t;

#ifdef _WIN32
    if (allow_flip_model) {
        void* hwnd = SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
        auto flip = std::make_unique<FlipPresenter>();
        std::string error;
        if (hwnd && flip->init(hwnd, error)) {
            flip_ = std::move(flip);
            std::printf("presentation: DXGI flip model\n");
        } else {
            std::printf("presentation: OpenGL swap (flip model unavailable: %s)\n", error.c_str());
        }
    } else {
        std::printf("presentation: OpenGL swap\n");
    }
#else
    (void)allow_flip_model;
#endif
    return true;
}

void Presenter::set_picture(const std::uint8_t* rgb, int w, int h, std::uint64_t serial, const Rect& ds) {
    picture_ds_ = ds;
    picture_on_ = rgb && w > 0 && h > 0;
    if (!picture_on_ || serial == picture_serial_) return;
    if (!picture_tex_) {
        GLuint t;
        glGenTextures(1, &t);
        picture_tex_ = t;
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, picture_tex_);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (w != picture_w_ || h != picture_h_) {
        glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGB8, w, h, 1, 0, GL_RGB, GL_UNSIGNED_BYTE, rgb);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        picture_w_ = w;
        picture_h_ = h;
    } else {
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, w, h, 1, GL_RGB, GL_UNSIGNED_BYTE, rgb);
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    picture_serial_ = serial;
}

void Presenter::shutdown() {
    if (kept_picture_) SDL_DestroySurface(kept_picture_);
    kept_picture_ = nullptr;
    if (!context_) return;
    close_second();
    flip_.reset();
    GLuint t = soft_tex_, b = vbo_, a = vao_;
    if (picture_tex_) {
        GLuint p = picture_tex_;
        glDeleteTextures(1, &p);
        picture_tex_ = 0;
        picture_w_ = picture_h_ = 0;
    }
    if (t) glDeleteTextures(1, &t);
    if (fill_fbo_) glDeleteFramebuffers(1, &fill_fbo_);
    if (fill_tex_) glDeleteTextures(1, &fill_tex_);
    fill_fbo_ = fill_tex_ = 0;
    if (probe_fbo_) glDeleteFramebuffers(1, &probe_fbo_);
    if (probe_tex_) glDeleteTextures(1, &probe_tex_);
    probe_fbo_ = probe_tex_ = 0;
    if (centre_fbo_) glDeleteFramebuffers(1, &centre_fbo_);
    centre_fbo_ = 0;
    if (b) glDeleteBuffers(1, &b);
    if (a) glDeleteVertexArrays(1, &a);
    if (program_) glDeleteProgram(program_);
    SDL_GL_DestroyContext(static_cast<SDL_GLContext>(context_));
    context_ = nullptr;
}

void Presenter::layout(int w, int h, const LayoutSettings& s) {
    width_ = w;
    height_ = h;
    layout_w_ = w;
    layout_h_ = h;
    layout_settings_ = s;
    fill_bars_ = s.fill_bars && s.layout == Layout::Single;
    int first = s.swap ? 1 : 0, second = 1 - first;
    bool show_second = s.second_screen;
    if (dungeon_ && !s.dungeon_inset) show_second = false;
    if (s.auto_main && s.layout == Layout::Single) {
        if (blank_[first] && !blank_[second]) std::swap(first, second);  // the preferred screen is blank: show the other
        if (blank_[second] || blank_[first]) show_second = false;        // a blank screen is not worth an inset
    }
    if (forced_main_ >= 0 && s.layout == Layout::Single) {  // a scene layout names the screen (no inset: its windows come over)
        first = forced_main_;
        second = 1 - first;
        show_second = false;
    }
    // Width over height of each screen: the top one is wider with widescreen.
    const float standard = float(kScreenW) / kScreenH;
    const float wide_aspect = float(kScreenW + 2 * wide_extra_) / kScreenH;
    const float aspect[2] = {wide_extra_ ? wide_aspect : standard, wide_both_ ? wide_aspect : standard};
    if (s.layout == Layout::Single || s.layout == Layout::Windows) {
        // The main screen as large as fits; the other in the bottom right corner, over the main one if it must.
        const float sh = std::min(float(h), w / aspect[first]), sw = sh * aspect[first];
        views_[0] = {first, {(w - sw) / 2, (h - sh) / 2, sw, sh}, 1.0f, false};
        view_count_ = 1;
        if (show_second && s.layout == Layout::Single) {
            const float ph = std::min(h * std::clamp(s.pip_size, 0.1f, 0.5f), w / aspect[second] / 2);
            const float pw = ph * aspect[second], margin = std::round(h * 0.015f);
            Rect r{margin, margin, pw, ph};  // top left: the bottom screen's dialogue boxes sit low and to the right
            if (s.pip_in_margin) {
                // The window is not 4:3: the bars beside or above/below the main screen are free. Use the larger one if the
                // picture fits there at a useful size (at least 14% of the window height).
                const float side = (w - sw) / 2, bar = (h - sh) / 2;
                const float side_h = std::min(h * 0.5f, (side - 2 * margin) / aspect[second]);
                const float bar_h = std::min(h * 0.5f, bar - 2 * margin);
                const bool use_side = side_h >= h * 0.14f && side_h >= bar_h, use_bar = bar_h >= h * 0.14f;
                if (use_side) {
                    const float mw = side_h * aspect[second];
                    r = {w - side + (side - mw) / 2, h - side_h - margin, mw, side_h};
                } else if (use_bar) {
                    r = {w - bar_h * aspect[second] - margin, margin, bar_h * aspect[second], bar_h};
                }
            }
            views_[1] = {second, r, std::clamp(s.pip_opacity, 0.2f, 1.0f), true};
            view_count_ = 2;
        }
        return;
    }
    if (s.layout == Layout::MainSide) {
        // The main screen as tall as the window allows while leaving the side screen at least 30% of its width,
        // pinned to the left; the side screen takes the rest of the width, aligned to the main screen's top, middle
        // or bottom.
        const float mh = std::min(float(h), w / (aspect[first] * 1.3f));
        const Rect main{0, std::round((h - mh) / 2), mh * aspect[first], mh};
        float sw = w - main.w, sh = sw / aspect[second];
        if (sh > h) {
            sh = float(h);
            sw = sh * aspect[second];
        }
        const float sx = main.w + (w - main.w - sw) / 2;
        const float sy = s.side_align == Align::Top      ? main.y
                         : s.side_align == Align::Bottom ? main.y + main.h - sh
                                                         : (h - sh) / 2;
        views_[0] = {first, main, 1.0f, false};
        views_[1] = {second, {sx, std::clamp(sy, 0.0f, h - sh), sw, sh}, 1.0f, false};
        view_count_ = 2;
        return;
    }
    const bool stacked = s.layout == Layout::Stacked;
    const float wa = aspect[first], wb = aspect[second];
    const float sh = stacked ? std::min(float(h) / 2, w / std::max(wa, wb)) : std::min(float(h), w / (wa + wb));
    const float wa_px = sh * wa, wb_px = sh * wb;
    if (stacked) {
        const float y = (h - sh * 2) / 2;
        views_[0] = {first, {(w - wa_px) / 2, y, wa_px, sh}, 1.0f, false};
        views_[1] = {second, {(w - wb_px) / 2, y + sh, wb_px, sh}, 1.0f, false};
    } else {
        const float x = (w - wa_px - wb_px) / 2, y = (h - sh) / 2;
        views_[0] = {first, {x, y, wa_px, sh}, 1.0f, false};
        views_[1] = {second, {x + wa_px, y, wb_px, sh}, 1.0f, false};
    }
    view_count_ = 2;
}

bool Presenter::track(const ntr::Frame* frame) {
    if (!frame || !context_ || !layout_settings_.auto_main || layout_settings_.layout != Layout::Single) return false;
    if (++track_tick_ % 6) return false;
    constexpr int kW = 128, kH = 96;
    if (!probe_fbo_) {
        glGenTextures(1, &probe_tex_);
        glBindTexture(GL_TEXTURE_2D, probe_tex_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kW * 2, kH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glGenFramebuffers(1, &probe_fbo_);
        glBindFramebuffer(GL_FRAMEBUFFER, probe_fbo_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, probe_tex_, 0);
    }
    const ScreenView views[2] = {{0, {0, 0, kW, kH}, 1.0f, false}, {1, {kW, 0, kW, kH}, 1.0f, false}};
    draw_views(probe_fbo_, kW * 2, kH, views, 2, frame, Filter::Linear);
    static std::vector<std::uint8_t> px;
    px.resize(size_t(kW) * 2 * kH * 4);
    glBindFramebuffer(GL_FRAMEBUFFER, probe_fbo_);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, kW * 2, kH, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    bool changed = false;
    for (int screen = 0; screen < 2; screen++) {
        int lit = 0;  // pixels with any visible content
        for (int y = 0; y < kH; y++)
            for (int x = 0; x < kW; x++) {
                const std::uint8_t* p = &px[(size_t(y) * kW * 2 + size_t(screen) * kW + x) * 4];
                if (std::max({p[0], p[1], p[2]}) > 16) lit++;
            }
        const bool blank = lit < 8;
        if (blank == blank_[screen]) {
            pending_count_[screen] = 0;
        } else if (blank == pending_blank_[screen] && pending_count_[screen] > 0) {
            if (++pending_count_[screen] >= 3) {  // ~18 frames of the same state
                blank_[screen] = blank;
                pending_count_[screen] = 0;
                changed = true;
                std::fprintf(stderr, "layout: %s screen is %s\n", screen ? "bottom" : "top", blank ? "blank" : "in use");
            }
        } else {
            pending_blank_[screen] = blank;
            pending_count_[screen] = 1;
        }
    }
    if (changed) layout(layout_w_, layout_h_, layout_settings_);
    return changed;
}

int Presenter::screen_at(float px, float py, float* local_x, float* local_y) const {
    for (int i = view_count_ - 1; i >= 0; i--) {
        const Rect& r = views_[i].rect;
        if (!r.contains(px, py)) continue;
        // (a wide view shows the DS screen's 256 pixels in its middle: x runs from -extra to 256 + extra)
        const float span = wide_view(views_[i].screen) ? float(kScreenW + 2 * wide_extra_) : float(kScreenW);
        *local_x = (px - r.x) / r.w * span - (span - kScreenW) / 2;
        *local_y = (py - r.y) / r.h * kScreenH;
        return views_[i].screen;
    }
    return -1;
}

float Presenter::largest_screen_height() const {
    float h = 0;
    for (int i = 0; i < view_count_; i++) h = std::max(h, views_[i].rect.h);
    if (window2_) h = std::max(h, view2_.rect.h);
    return h;
}

void Presenter::draw(const ntr::Frame* frame, Filter filter) {
#ifdef _WIN32
    target_ = flip_ ? flip_->begin(width_, height_) : 0;
#endif
    draw_views(target_, width_, height_, views_, view_count_, frame, filter);
    if (frame) draw_items(frame);
    if (stylus_on_ && frame) draw_stylus();
}

// The overlay's bars (flat rectangles) and regions (a piece of a DS screen drawn at another size and place).
void Presenter::draw_items(const ntr::Frame* frame) {
    if (items_.empty()) return;
    glBindFramebuffer(GL_FRAMEBUFFER, target_);
    glViewport(0, 0, width_, height_);
    glEnable(GL_SCISSOR_TEST);
    for (const OverlayItem& it : items_) {
        if (it.kind != OverlayItem::Bar) continue;
        glScissor(int(it.dst.x), height_ - int(it.dst.y + it.dst.h), std::max(1, int(it.dst.w)), std::max(1, int(it.dst.h)));
        glClearColor(it.r, it.g, it.b, 1);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    glDisable(GL_SCISSOR_TEST);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, frame->top ? soft_tex_ : frame->gl_texture);
    glUseProgram(program_);
    glUniform1i(u_tex_, 0);
    glUniform1i(u_sharp_, 0);
    glUniform1f(u_opacity_, 1.0f);
    glBindVertexArray(vao_);
    glDisable(GL_BLEND);
    for (const OverlayItem& it : items_) {
        if (it.kind != OverlayItem::Region) continue;
        const Rect& d = it.dst;
        glUniform4f(u_dest_, d.x / width_ * 2 - 1, 1 - d.y / height_ * 2, (d.x + d.w) / width_ * 2 - 1,
                    1 - (d.y + d.h) / height_ * 2);
        // (the bottom screen is the middle of a widescreen output; the top screen fills it)
        const bool wide = frame->wide_extra > 0 && !frame->top;  // (the DS screen's 256 pixels are the middle of either screen)
        const float inner = wide ? float(kScreenW) / (kScreenW + 2 * frame->wide_extra) : 1.0f, off = (1 - inner) / 2;
        glUniform2f(u_uv_x_, off + inner * it.src.x / kScreenW, off + inner * (it.src.x + it.src.w) / kScreenW);
        glUniform2f(u_uv_y_, it.src.y / kScreenH, (it.src.y + it.src.h) / kScreenH);
        glUniform1f(u_layer_, float(it.screen));
        glUniform2f(u_out_size_, d.w, d.h);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    glUniform2f(u_uv_y_, 0.0f, 1.0f);
    glUseProgram(0);
}

// A small square cursor (white, black outline; red while pressed) where the stylus is on the bottom screen's view.
void Presenter::draw_stylus() {
    for (int i = view_count_ - 1; i >= 0; i--) {
        if (views_[i].screen != 1) continue;
        const Rect& r = views_[i].rect;
        const float span = wide_view(1) ? float(kScreenW + 2 * wide_extra_) : float(kScreenW), pad = (span - kScreenW) / 2;
        const float cx = r.x + (stylus_x_ + pad) / span * r.w, cy = r.y + stylus_y_ / kScreenH * r.h;
        const int u = std::max(2, height_ / 200);  // unit: half the white square's side
        glBindFramebuffer(GL_FRAMEBUFFER, target_);
        glEnable(GL_SCISSOR_TEST);
        auto square = [&](int half, float rr, float gg, float bb) {
            glScissor(int(cx) - half, height_ - int(cy) - half, 2 * half, 2 * half);
            glClearColor(rr, gg, bb, 1);
            glClear(GL_COLOR_BUFFER_BIT);
        };
        square(u * 2, 0, 0, 0);
        if (stylus_down_) square(u, 1, 0.15f, 0.15f);
        else square(u, 1, 1, 1);
        glDisable(GL_SCISSOR_TEST);
        return;
    }
}

void Presenter::draw_views(unsigned target, int width, int height, const ScreenView* views, int count,
                           const ntr::Frame* frame, Filter filter) {
    // Bars beside or above the main screen: fill them with a dim, blurred copy of it (the screen drawn small is the blur).
    const bool bars = fill_bars_ && !in_fill_ && frame && count > 0 && !views[0].framed &&
                      (views[0].rect.w < width - 1 || views[0].rect.h < height - 1);
    if (bars) {
        constexpr int kBlurW = 64, kBlurH = 48;
        if (!fill_fbo_) {
            GLuint t, f;
            glGenTextures(1, &t);
            glBindTexture(GL_TEXTURE_2D_ARRAY, t);
            glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, kBlurW, kBlurH, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glGenFramebuffers(1, &f);
            glBindFramebuffer(GL_FRAMEBUFFER, f);
            glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, t, 0, 0);
            fill_tex_ = t;
            fill_fbo_ = f;
        }
        const ScreenView small{views[0].screen, {0, 0, kBlurW, kBlurH}, 1.0f, false};
        in_fill_ = true;
        draw_views(fill_fbo_, kBlurW, kBlurH, &small, 1, frame, Filter::Linear);
        in_fill_ = false;
    }
    // The map's edges (set_map_edges): a quarter-size copy of the map's screen, each texel the average of 4 x 4 DS pixels, for
    // the blur past them.
    const bool edges = edges_on_ && !in_fill_ && frame && !frame->top && frame->wide_extra > 0 && frame->wide_2d;
    if (edges) {
        const int bw = (kScreenW + 2 * frame->wide_extra) / 4, bh = kScreenH / 4;
        if (!edge_fbo_ || edge_w_ != bw) {
            if (!edge_fbo_) {
                glGenTextures(1, &edge_tex_);
                glGenFramebuffers(1, &edge_fbo_);
            }
            glBindTexture(GL_TEXTURE_2D_ARRAY, edge_tex_);
            glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, bw, bh, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindFramebuffer(GL_FRAMEBUFFER, edge_fbo_);
            glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, edge_tex_, 0, 0);
            edge_w_ = bw;
        }
        glBindFramebuffer(GL_FRAMEBUFFER, edge_fbo_);
        glDisable(GL_BLEND);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glViewport(0, 0, bw, bh);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D_ARRAY, frame->gl_texture);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glUseProgram(program_);
        glUniform1i(u_tex_, 0);
        glUniform1i(u_box_, 1);
        glUniform1i(u_sharp_, 0);
        glUniform4f(u_edges_, 0, 0, 0, 0);
        glUniform2f(u_span_, float(-frame->wide_extra), float(kScreenW + 2 * frame->wide_extra));
        glUniform2f(u_uv_x_, 0.0f, 1.0f);
        glUniform2f(u_uv_y_, 0.0f, 1.0f);
        glUniform4f(u_dest_, -1, 1, 1, -1);
        glUniform1f(u_layer_, float(edges_screen_));
        glUniform1f(u_opacity_, 1.0f);
        glBindVertexArray(vao_);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glUniform1i(u_box_, 0);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D_ARRAY, edge_tex_);
        glActiveTexture(GL_TEXTURE0);
        glUseProgram(0);
    }
    // melonDS's GL renderers share this context: put back the state the screen pass relies on.
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glViewport(0, 0, width, height);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);

    if (frame) {
        glActiveTexture(GL_TEXTURE0);
        if (frame->top) {
            glBindTexture(GL_TEXTURE_2D_ARRAY, soft_tex_);
            glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, kScreenW, kScreenH, 1, GL_BGRA, GL_UNSIGNED_BYTE, frame->top);
            glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 1, kScreenW, kScreenH, 1, GL_BGRA, GL_UNSIGNED_BYTE,
                            frame->bottom);
        } else {
            glBindTexture(GL_TEXTURE_2D_ARRAY, frame->gl_texture);
        }
        const GLint f = filter == Filter::Nearest ? GL_NEAREST : GL_LINEAR;
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, f);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, f);

        glUseProgram(program_);
        glUniform2f(u_uv_y_, 0.0f, 1.0f);
        glUniform4f(u_edges_, 0, 0, 0, 0);
        glUniform1i(u_box_, 0);
        glUniform1i(u_soft_, in_fill_ ? 1 : 0);
        glUniform1i(u_blur_, 1);
        glUniform1i(u_tex_, 0);
        glUniform1i(u_sharp_, filter == Filter::Sharp);
        glBindVertexArray(vao_);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        if (bars) {
            const Rect& m = views[0].rect;
            const float a = m.w / m.h;  // the blurred copy covers the whole window with the main screen's aspect ratio
            const float cw = std::max(float(width), height * a), ch = cw / a;
            const Rect c{(width - cw) / 2, (height - ch) / 2, cw, ch};
            glBindTexture(GL_TEXTURE_2D_ARRAY, fill_tex_);
            glUniform1i(u_sharp_, 0);
            glUniform2f(u_uv_x_, 0.0f, 1.0f);
            // (the blur texture was drawn into a framebuffer, so its rows run bottom to top: swap the top and bottom edges)
            glUniform4f(u_dest_, c.x / width * 2 - 1, 1 - (c.y + c.h) / height * 2, (c.x + c.w) / width * 2 - 1,
                        1 - c.y / height * 2);
            glUniform1f(u_layer_, 0.0f);
            glUniform2f(u_out_size_, c.w, c.h);
            glUniform1f(u_opacity_, 0.4f);
            glUniform1i(u_soft_, 2);
            glEnable(GL_BLEND);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glDisable(GL_BLEND);
            glUniform1i(u_soft_, 0);
            glUniform1i(u_sharp_, filter == Filter::Sharp);
            glBindTexture(GL_TEXTURE_2D_ARRAY, frame->top ? soft_tex_ : frame->gl_texture);
        }
        for (int i = 0; i < count; i++) {
            const ScreenView& v = views[i];
            const Rect& r = v.rect;
            if (v.framed && v.opacity >= 1.0f) {
                // A thin border sets the picture-in-picture apart from the screen under it.
                const int b = std::max(2, height / 400);
                glEnable(GL_SCISSOR_TEST);
                glScissor(int(r.x) - b, height - int(r.y + r.h) - b, int(r.w) + 2 * b, int(r.h) + 2 * b);
                glClearColor(0.55f, 0.6f, 0.7f, 1);
                glClear(GL_COLOR_BUFFER_BIT);
                glDisable(GL_SCISSOR_TEST);
            }
            if (v.opacity < 1.0f) glEnable(GL_BLEND);
            // The renderer's output is wider with widescreen: the bottom screen is its middle part.
            const bool wide = frame->wide_extra > 0 && !frame->top && !frame->wide_2d;
            const float inner = wide ? float(kScreenW) / (kScreenW + 2 * frame->wide_extra) : 1.0f;
            const float u0 = v.screen == 1 ? (1 - inner) / 2 : 0.0f, u1 = v.screen == 1 ? 1 - u0 : 1.0f;
            glUniform2f(u_uv_x_, u0, u1);
            const Rect& pr = r;
            glUniform4f(u_dest_, pr.x / width * 2 - 1, 1 - pr.y / height * 2, (pr.x + pr.w) / width * 2 - 1,
                        1 - (pr.y + pr.h) / height * 2);
            glUniform1f(u_layer_, float(v.screen));
            glUniform2f(u_out_size_, v.screen == 1 && inner < 1.0f ? pr.w / inner : pr.w, pr.h);
            glUniform1f(u_opacity_, v.opacity);
            // (the map's edges: the screen showing the map, in a wide GL picture whose screens both fill the texture)
            glUniform4f(u_edges_, edges_[0], edges_[1], edges_[2], edges && v.screen == edges_screen_ ? 1.0f : 0.0f);
            glUniform3fv(u_exits_, kMaxExits, exits_);
            glUniform1i(u_exit_count_, exit_count_);
            glUniform2f(u_span_, float(-frame->wide_extra), float(kScreenW + 2 * frame->wide_extra));
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glUniform4f(u_edges_, 0, 0, 0, 0);
            if (picture_on_ && picture_tex_ && v.screen == 0) draw_picture(r, v.opacity, filter, width, height, frame);
            glDisable(GL_BLEND);
        }
        glUseProgram(0);
    }
}

// The set_picture picture over the part of the top screen (drawn into `r`) that it covers.
void Presenter::draw_picture(const Rect& r, float opacity, Filter filter, int width, int height, const ntr::Frame* frame) {
    // The widescreen renderer's output is wider than the DS screen: its middle part is the 256 pixels the game draws.
    const bool wide = frame->wide_extra > 0 && !frame->top && !frame->wide_2d;
    const float inner = wide ? float(kScreenW) / (kScreenW + 2 * frame->wide_extra) : 1.0f;
    const float fx0 = (1 - inner) / 2 + inner * picture_ds_.x / kScreenW, fx1 = (1 - inner) / 2 + inner * (picture_ds_.x + picture_ds_.w) / kScreenW;
    const float fy0 = picture_ds_.y / kScreenH, fy1 = (picture_ds_.y + picture_ds_.h) / kScreenH;
    const Rect d{r.x + r.w * fx0, r.y + r.h * fy0, r.w * (fx1 - fx0), r.h * (fy1 - fy0)};
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, picture_tex_);
    const GLint f = filter == Filter::Nearest ? GL_NEAREST : GL_LINEAR;
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, f);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, f);
    glUniform2f(u_uv_x_, 0.0f, 1.0f);
    glUniform4f(u_dest_, d.x / width * 2 - 1, 1 - d.y / height * 2, (d.x + d.w) / width * 2 - 1, 1 - (d.y + d.h) / height * 2);
    glUniform1f(u_layer_, 0.0f);
    glUniform2f(u_out_size_, d.w, d.h);
    glUniform1f(u_opacity_, opacity);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindTexture(GL_TEXTURE_2D_ARRAY, frame->top ? soft_tex_ : frame->gl_texture);  // (the screens' texture, for the next view)
}

bool Presenter::open_second(SDL_Window* window, bool allow_flip_model) {
    close_second();
    window2_ = window;
#ifdef _WIN32
    if (allow_flip_model && flip_) {  // (the first window's choice: a GL swap if it had none)
        void* hwnd = SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
        auto flip = std::make_unique<FlipPresenter>();
        std::string error;
        if (hwnd && flip->init(hwnd, error))
            flip2_ = std::move(flip);
        else
            std::printf("second window: OpenGL swap (flip model unavailable: %s)\n", error.c_str());
    }
#else
    (void)allow_flip_model;
#endif
    return true;
}

void Presenter::close_second() {
    flip2_.reset();
    window2_ = nullptr;
}

void Presenter::layout_second(int w, int h, const LayoutSettings& s) {
    width2_ = w;
    height2_ = h;
    const int second = s.swap ? 0 : 1;  // the screen that is not the main window's
    const float aspect = second == 0 && wide_extra_ ? float(kScreenW + 2 * wide_extra_) / kScreenH
                                                    : float(kScreenW) / kScreenH;
    const float sh = std::min(float(h), w / aspect), sw = sh * aspect;
    view2_ = {second, {(w - sw) / 2, (h - sh) / 2, sw, sh}, 1.0f, false};
}

int Presenter::screen_at_second(float px, float py, float* local_x, float* local_y) const {
    if (!window2_ || !view2_.rect.contains(px, py)) return -1;
    *local_x = (px - view2_.rect.x) / view2_.rect.w * kScreenW;
    *local_y = (py - view2_.rect.y) / view2_.rect.h * kScreenH;
    return view2_.screen;
}

void Presenter::show_second(const ntr::Frame* frame, Filter filter, const char* screenshot) {
    unsigned target = 0;
#ifdef _WIN32
    if (flip2_) target = flip2_->begin(width2_, height2_);
#endif
    if (!flip2_) {
        SDL_GL_MakeCurrent(window2_, static_cast<SDL_GLContext>(context_));
        SDL_GL_SetSwapInterval(0);
    }
    draw_views(target, width2_, height2_, &view2_, 1, frame, filter);
    if (screenshot) {  // (named like the first window's, with -window2 before the extension)
        std::string path = screenshot;
        const size_t dot = path.rfind('.');
        path.insert(dot == std::string::npos ? path.size() : dot, "-window2");
        save_png(path.c_str(), target, width2_, height2_);
    }
#ifdef _WIN32
    if (flip2_) {
        flip2_->present(false);  // (at once: the first window's vsync is the one that paces the frames)
        return;
    }
#endif
    SDL_GL_SwapWindow(window2_);
    SDL_GL_MakeCurrent(window_, static_cast<SDL_GLContext>(context_));
    SDL_GL_SetSwapInterval(flip_ || !vsync_ ? 0 : 1);
}

void Presenter::swap(const char* screenshot) {
    if (screenshot) save_png(screenshot, target_, width_, height_);
    if (hash_pictures_) {
        if (SDL_Surface* surf = read_back(target_, width_, height_)) {
            picture_hash_ = ntr::hash64(surf->pixels, size_t(surf->pitch) * size_t(surf->h), picture_hash_);
            if (keep_picture_) std::swap(surf, kept_picture_);
            if (surf) SDL_DestroySurface(surf);
        }
    }
#ifdef _WIN32
    if (flip_) {
        flip_->present(vsync_, tearing_);
        return;
    }
#endif
    SDL_GL_SwapWindow(window_);
}

void Presenter::set_vsync(bool on) {
    if (on == vsync_) return;
    vsync_ = on;
    if (!flip_) SDL_GL_SetSwapInterval(on ? 1 : 0);  // (a GL swap with vsync waits for the refresh itself)
}

void Presenter::wait_for_refresh() {
#ifdef _WIN32
    if (flip_ && vsync_) flip_->wait();
#endif
}

bool Presenter::tearing_supported() const {
#ifdef _WIN32
    if (flip_) return flip_->tearing_supported();
#endif
    return true;  // (a GL swap without vsync tears by itself)
}

float Presenter::refresh_rate() const {
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window_));
    return mode ? mode->refresh_rate : 0.0f;
}

}  // namespace video
