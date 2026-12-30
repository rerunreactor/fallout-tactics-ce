#pragma once
#include <SDL.h>
#include <algorithm>
#include <cstdint>
#include <vector>

namespace game {
// Map pixels and UI pixels have independent coordinate systems. Round only
// once, then use the actual dimensions for both picking and drawing.
struct MapLayer {
    int w = 1, h = 1, outW = 1, outH = 1;
    std::vector<uint8_t> pixels;
    void Resize(int width, int height, int percent, bool allocate = true) {
        outW = std::max(1, width);
        outH = std::max(1, height);
        w = std::max(1, (outW * 100 + percent / 2) / percent);
        h = std::max(1, (outH * 100 + percent / 2) / percent);
        if (allocate) pixels.resize(static_cast<size_t>(w) * h * 4);
    }
    int X(int x) const { return x * w / outW; }
    int Y(int y) const { return y * h / outH; }
    int ScreenX(int x) const { return x * outW / w; }
    int ScreenY(int y) const { return y * outH / h; }
    void Composite(uint8_t* dst, int stride, bool smooth) {
        auto surface = [](uint8_t* p, int width, int height, int pitch) {
            return SDL_CreateRGBSurfaceWithFormatFrom(p, width, height, 32, pitch,
                                                      SDL_PIXELFORMAT_RGBA32);
        };
        SDL_Surface* src = surface(pixels.data(), w, h, w * 4);
        SDL_Surface* out = surface(dst, outW, outH, stride);
        if (src && out) {
            SDL_SetSurfaceBlendMode(src, SDL_BLENDMODE_NONE);
#if SDL_VERSION_ATLEAST(2, 0, 16)
            if (!smooth || SDL_SoftStretchLinear(src, nullptr, out, nullptr) != 0)
#else
            (void)smooth;
#endif
                SDL_SoftStretch(src, nullptr, out, nullptr);
        }
        SDL_FreeSurface(out);
        SDL_FreeSurface(src);
    }
};
}  // namespace game
