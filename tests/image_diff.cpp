// image_diff A.png B.png MAX_PIXELS MAX_DELTA: compares two pictures of the same size. Prints how many pixels differ and the
// largest channel difference; exit 0 when both are within the limits, 1 when not, 2 when a picture cannot be read or the sizes
// differ. For pictures a GPU draws with a little run-to-run noise (RmlUi box-shadow textures under the offscreen video driver,
// see bug_report.cmake), where an exact hash would fail although nothing visible changed.
#include <SDL3/SDL.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>

static SDL_Surface* load(const char* path) {
    SDL_Surface* s = SDL_LoadPNG(path);
    if (!s) { std::fprintf(stderr, "image_diff: %s: %s\n", path, SDL_GetError()); return nullptr; }
    SDL_Surface* c = SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(s);
    return c;
}

int main(int argc, char** argv) {
    if (argc != 5) { std::fprintf(stderr, "usage: image_diff A.png B.png MAX_PIXELS MAX_DELTA\n"); return 2; }
    SDL_Surface* a = load(argv[1]);
    SDL_Surface* b = load(argv[2]);
    if (!a || !b || a->w != b->w || a->h != b->h) {
        if (a && b) std::fprintf(stderr, "image_diff: sizes differ (%dx%d, %dx%d)\n", a->w, a->h, b->w, b->h);
        return 2;
    }
    long pixels = 0;
    int delta = 0, first_x = -1, first_y = -1;
    for (int y = 0; y < a->h; ++y) {
        const auto* pa = static_cast<const Uint8*>(a->pixels) + size_t(y) * a->pitch;
        const auto* pb = static_cast<const Uint8*>(b->pixels) + size_t(y) * b->pitch;
        for (int x = 0; x < a->w; ++x) {
            int d = 0;
            for (int k = 0; k < 4; ++k) d = std::max(d, std::abs(int(pa[4 * x + k]) - int(pb[4 * x + k])));
            if (!d) continue;
            if (!pixels++) first_x = x, first_y = y;
            delta = std::max(delta, d);
        }
    }
    std::printf("image_diff: %ld pixels differ, max delta %d (first at %d,%d)\n", pixels, delta, first_x, first_y);
    SDL_DestroySurface(a);
    SDL_DestroySurface(b);
    return pixels <= std::atol(argv[3]) && delta <= std::atoi(argv[4]) ? 0 : 1;
}
