#pragma once

// Level themes for NSMB2. Only two choices remain:
//   Normal: no theme; the frame is shown untouched.
//   Anime:  bright cel-shaded anime filter (see theme_postfx.h) with pastel
//           sparkles, soft bokeh and falling petals.
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace frontend {

enum LevelThemeId : int {
    THEME_NORMAL = 0,
    THEME_ANIME = 1,
    LEVEL_THEME_COUNT = 2,
};

// Older settings files could hold 0..8. Anime ids (1, old 3 and old Lite Anime 7)
// map to Anime; everything else maps to Normal.
inline int level_theme_clamp(int id) {
    return (id == THEME_ANIME || id == 3 || id == 7) ? THEME_ANIME : THEME_NORMAL;
}

inline const char *level_theme_label(int id) {
    return level_theme_clamp(id) == THEME_ANIME ? "Anime" : "Normal";
}

class LevelThemeOverlay {
public:
    LevelThemeOverlay() = default;
    ~LevelThemeOverlay() { release(); }
    LevelThemeOverlay(const LevelThemeOverlay &) = delete;
    LevelThemeOverlay &operator=(const LevelThemeOverlay &) = delete;

    // Draws the theme over the level frame in logical canvas coordinates.
    void render(SDL_Renderer *renderer, int logical_w, int logical_h, int theme_id) {
        if (!renderer || logical_w <= 0 || logical_h <= 0) return;
        if (level_theme_clamp(theme_id) != THEME_ANIME) return;
        const float W = float(logical_w), H = float(logical_h);
        SDL_FRect full{0.0f, 0.0f, W, H};
        ensure(renderer, logical_w, logical_h);
        if (!renderer_) return;
        const float t = float(SDL_GetTicks()) * 0.001f;

        // 1. Full-frame multiply grade.
        SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_MUL);
        SDL_SetRenderDrawColor(renderer_, 244, 248, 255, 255);
        SDL_RenderFillRect(renderer_, &full);

        // 2. Tinted light wash and vignette.
        SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
        if (grade_) {
            SDL_SetTextureColorMod(grade_, 255, 255, 255);
            SDL_SetTextureAlphaMod(grade_, 255);
            SDL_RenderTexture(renderer_, grade_, nullptr, &full);
        }

        // 3. Anime sparkles and soft pastel bokeh.
        for (int i = 0; i < 26; ++i) {
            const float x = theme_wrap(theme_hash(i, 51) * W + t * (3.0f + theme_hash(i, 52) * 6.0f), W);
            const float y =
                H - theme_wrap(theme_hash(i, 53) * H + t * (4.0f + theme_hash(i, 54) * 5.0f), H + 20.0f) - 10.0f;
            const float tw = 0.5f + 0.5f * std::sin(t * (2.2f + theme_hash(i, 55) * 3.0f) + i * 1.9f);
            const Uint8 r = i % 3 == 0 ? 255 : i % 3 == 1 ? 255 : 180;
            const Uint8 g = i % 3 == 0 ? 240 : i % 3 == 1 ? 190 : 235;
            const Uint8 b = i % 3 == 0 ? 250 : i % 3 == 1 ? 235 : 255;
            draw_sprite(sparkle_, x, y, 5.0f + 9.0f * tw, double(t * 22.0f + i * 29.0f), r, g, b,
                        Uint8(80 + 150 * tw));
        }
        for (int i = 0; i < 18; ++i) {
            const float x = theme_wrap(theme_hash(i, 61) * W + std::sin(t * 0.4f + i) * 12.0f, W);
            const float y = theme_wrap(theme_hash(i, 62) * H + t * (1.5f + theme_hash(i, 63) * 3.0f), H);
            const float pulse = 0.6f + 0.4f * std::sin(t * 1.1f + i * 2.3f);
            draw_sprite(glow_, x, y, 9.0f + theme_hash(i, 64) * 18.0f, 0.0, 255, 205, 240,
                        Uint8(24 + 36 * pulse));
        }
        // Falling petals for the anime spring feeling.
        for (int i = 0; i < 10; ++i) {
            const float fall = 0.03f + theme_hash(i, 71) * 0.03f;
            const float ph = theme_hash(i, 72) * 6.2831853f;
            const float prog = theme_wrap(theme_hash(i, 73) + t * fall, 1.0f);
            const float y = -16.0f + prog * (H + 32.0f);
            const float x =
                theme_wrap(theme_hash(i, 74) * W + std::sin(t * 0.8f + ph) * 18.0f - prog * 22.0f + 20.0f, W + 40.0f) -
                20.0f;
            const double angle = double(t * (40.0f + 60.0f * theme_hash(i, 75)) + theme_hash(i, 76) * 360.0f);
            draw_sprite(petal_, x, y, 7.5f + 5.0f * theme_hash(i, 77), angle, 255, 225, 238, 220);
        }
    }

private:
    static float theme_hash(int i, int salt) {
        uint32_t x = uint32_t(i * 374761393 + salt * 668265263);
        x = (x ^ (x >> 13)) * 1274126177u;
        x ^= x >> 16;
        return float(x & 0x00FFFFFFu) / 16777216.0f;
    }

    static float theme_wrap(float v, float span) {
        v = std::fmod(v, span);
        return v < 0.0f ? v + span : v;
    }

    static Uint8 byte(float v) { return Uint8(std::lround(std::clamp(v, 0.0f, 255.0f))); }

    static SDL_Texture *make_texture(SDL_Renderer *r, int w, int h, const std::vector<Uint8> &rgba,
                                     SDL_BlendMode blend) {
        if (!r || w <= 0 || h <= 0) return nullptr;
        SDL_Texture *t = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
        if (!t) return nullptr;
        SDL_UpdateTexture(t, nullptr, rgba.data(), w * 4);
        SDL_SetTextureBlendMode(t, blend);
        SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
        return t;
    }

    // Soft round white glow, tinted when drawn.
    static SDL_Texture *make_glow(SDL_Renderer *r) {
        constexpr int S = 64;
        std::vector<Uint8> px(size_t(S) * S * 4, 0);
        for (int y = 0; y < S; ++y) {
            for (int x = 0; x < S; ++x) {
                const float fx = (float(x) + 0.5f) / S * 2.0f - 1.0f;
                const float fy = (float(y) + 0.5f) / S * 2.0f - 1.0f;
                const float rr = std::sqrt(fx * fx + fy * fy);
                const float f = std::clamp(1.0f - rr, 0.0f, 1.0f);
                Uint8 *o = &px[(size_t(y) * S + x) * 4];
                o[0] = 255;
                o[1] = 255;
                o[2] = 255;
                o[3] = byte(f * f * 255.0f);
            }
        }
        return make_texture(r, S, S, px, SDL_BLENDMODE_ADD);
    }

    // Four-point star glint with a bright core.
    static SDL_Texture *make_sparkle(SDL_Renderer *r) {
        constexpr int S = 64;
        std::vector<Uint8> px(size_t(S) * S * 4, 0);
        for (int y = 0; y < S; ++y) {
            for (int x = 0; x < S; ++x) {
                const float fx = (float(x) + 0.5f) / S * 2.0f - 1.0f;
                const float fy = (float(y) + 0.5f) / S * 2.0f - 1.0f;
                const float ax = std::abs(fx), ay = std::abs(fy);
                const float horizontal = std::exp(-(ay * 15.0f + ax * 2.2f));
                const float vertical = std::exp(-(ax * 15.0f + ay * 2.2f));
                const float core = std::exp(-(ax * ax + ay * ay) * 42.0f);
                const float v = std::clamp(std::max({horizontal, vertical, core}), 0.0f, 1.0f);
                Uint8 *o = &px[(size_t(y) * S + x) * 4];
                o[0] = 255;
                o[1] = 255;
                o[2] = 255;
                o[3] = byte(v * 255.0f);
            }
        }
        return make_texture(r, S, S, px, SDL_BLENDMODE_ADD);
    }

    // Soft pink cherry blossom petal (two overlapping oval lobes with a top notch).
    static SDL_Texture *make_petal(SDL_Renderer *r) {
        constexpr int S = 48;
        std::vector<Uint8> px(size_t(S) * S * 4, 0);
        for (int y = 0; y < S; ++y) {
            for (int x = 0; x < S; ++x) {
                const float u = (float(x) + 0.5f) / S * 2.0f - 1.0f;
                const float v = (float(y) + 0.5f) / S * 2.0f - 1.0f;
                const float e1 =
                    ((u + 0.13f) / 0.40f) * ((u + 0.13f) / 0.40f) + (v / 0.80f) * (v / 0.80f);
                const float e2 =
                    ((u - 0.13f) / 0.40f) * ((u - 0.13f) / 0.40f) + (v / 0.80f) * (v / 0.80f);
                const float e = std::min(e1, e2);
                const float cov = std::clamp((1.0f - e) / 0.16f, 0.0f, 1.0f);
                if (cov <= 0.0f) continue;
                const float center = std::clamp(1.0f - std::sqrt(std::max(e, 0.0f)), 0.0f, 1.0f);
                Uint8 *o = &px[(size_t(y) * S + x) * 4];
                o[0] = 255;
                o[1] = byte(150.0f + 95.0f * center);
                o[2] = byte(195.0f + 45.0f * center);
                o[3] = byte(cov * 255.0f);
            }
        }
        return make_texture(r, S, S, px, SDL_BLENDMODE_BLEND);
    }

    // Vertical pastel wash with a soft edge vignette, rebuilt on size change.
    static SDL_Texture *make_grade(SDL_Renderer *r, int w, int h) {
        struct Stop {
            float t, r, g, b, a;
        };
        std::vector<Stop> stops = {{0.0f, 255, 240, 250, 0.06f},
                                   {0.5f, 210, 236, 255, 0.07f},
                                   {1.0f, 255, 210, 238, 0.10f}};
        const float vr = 255, vg = 190, vb = 235, va = 0.20f;
        const int S = 2;
        const int pw = w * S, ph = h * S;
        std::vector<Uint8> px(size_t(pw) * size_t(ph) * 4, 0);
        for (int y = 0; y < ph; ++y) {
            const float v = (float(y) + 0.5f) / float(ph);
            size_t seg = 0;
            while (seg + 2 < stops.size() && v > stops[seg + 1].t) ++seg;
            const Stop &a = stops[seg], &b = stops[std::min(seg + 1, stops.size() - 1)];
            const float k = b.t > a.t ? std::clamp((v - a.t) / (b.t - a.t), 0.0f, 1.0f) : 0.0f;
            const float gr = a.r + (b.r - a.r) * k, gg = a.g + (b.g - a.g) * k, gb = a.b + (b.b - a.b) * k;
            const float ga = a.a + (b.a - a.a) * k;
            for (int x = 0; x < pw; ++x) {
                const float u = (float(x) + 0.5f) / float(pw);
                const float dx = (u - 0.5f) * 2.0f, dy = (v - 0.5f) * 2.0f;
                const float d = std::sqrt(dx * dx * 0.85f + dy * dy * 0.85f);
                const float vig = std::clamp((d - 0.55f) / 0.75f, 0.0f, 1.0f);
                const float v_alpha = va * vig * vig;
                const float out_a = ga + v_alpha * (1.0f - ga);
                const float inv = out_a > 0.0001f ? 1.0f / out_a : 0.0f;
                Uint8 *o = &px[(size_t(y) * pw + x) * 4];
                o[0] = byte((gr * ga + vr * v_alpha * (1.0f - ga)) * inv);
                o[1] = byte((gg * ga + vg * v_alpha * (1.0f - ga)) * inv);
                o[2] = byte((gb * ga + vb * v_alpha * (1.0f - ga)) * inv);
                o[3] = byte(out_a * 255.0f);
            }
        }
        return make_texture(r, pw, ph, px, SDL_BLENDMODE_BLEND);
    }

    void draw_sprite(SDL_Texture *t, float cx, float cy, float size, double angle, Uint8 r, Uint8 g, Uint8 b,
                     Uint8 a) const {
        if (!t) return;
        SDL_SetTextureColorMod(t, r, g, b);
        SDL_SetTextureAlphaMod(t, a);
        SDL_FRect dst{cx - size * 0.5f, cy - size * 0.5f, size, size};
        SDL_RenderTextureRotated(renderer_, t, nullptr, &dst, angle, nullptr, SDL_FLIP_NONE);
    }

    void release_sprites() {
        if (glow_) SDL_DestroyTexture(glow_), glow_ = nullptr;
        if (sparkle_) SDL_DestroyTexture(sparkle_), sparkle_ = nullptr;
        if (petal_) SDL_DestroyTexture(petal_), petal_ = nullptr;
    }

    void release() {
        release_sprites();
        if (grade_) SDL_DestroyTexture(grade_), grade_ = nullptr;
        renderer_ = nullptr;
        w_ = h_ = 0;
    }

    void ensure(SDL_Renderer *r, int w, int h) {
        if (r != renderer_) {
            release();
            renderer_ = r;
        }
        if (!glow_) glow_ = make_glow(r);
        if (!sparkle_) sparkle_ = make_sparkle(r);
        if (!petal_) petal_ = make_petal(r);
        if (grade_ && w == w_ && h == h_) return;
        if (grade_) SDL_DestroyTexture(grade_), grade_ = nullptr;
        grade_ = make_grade(r, w, h);
        w_ = w;
        h_ = h;
    }

    SDL_Renderer *renderer_ = nullptr;
    int w_ = 0, h_ = 0;
    SDL_Texture *grade_ = nullptr;
    SDL_Texture *glow_ = nullptr;
    SDL_Texture *sparkle_ = nullptr;
    SDL_Texture *petal_ = nullptr;
};

} // namespace frontend
