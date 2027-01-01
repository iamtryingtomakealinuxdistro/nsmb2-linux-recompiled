#pragma once

// In-level HUD styled like the New Super Mario Bros. 2 action screen:
//   top-left:     lives (Mario's red cap with a white M), coins, Star Coins and world/course
//   top-right:    clock, time remaining and score
//
// The HUD floats directly over the game with no card and no thick outline. Text
// and icons use a light soft shadow so they stay readable on bright scenes while
// the frame stays visible through them. The game's native top-screen Star Coin
// and clock sprites are painted over with clean sky copied from the same top rows
// beside the HUD before the HUD is drawn. The floating FPS counter lives in the
// Settings menu overlay (see resolution_menu.h).
//
// All values come from the pinned European NSMB2 (CTR-P-ABEP) guest memory,
// guarding every address with mem::is_committed. Icons are drawn procedurally
// at high resolution so they stay crisp on the 4K and 8K presets.
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "menu_font_data.h"
#include "memory.h"

namespace frontend {

class StatusHud {
public:
    StatusHud() = default;
    ~StatusHud() { release_textures(); }
    StatusHud(const StatusHud &) = delete;
    StatusHud &operator=(const StatusHud &) = delete;

    // True while a level is running with valid state.
    bool in_level() const { return in_level_; }

    // Read the game state before drawing a frame. Safe to call at any time.
    void update() {
        const uint32_t scene_word = read32(0x005EE930);
        scene_ = uint16_t(scene_word >> 16);
        const uint32_t base = read32(0x005E61E8);
        in_level_ = scene_ == 16 && base >= 0x08000000 && base < 0x30000000 &&
                    mem::is_committed(base + 0xB8);
        if (!in_level_) return;

        // Level state layout (European original, pinned):
        //   +0x80 lives, +0xB0 coins, +0xB4 score, +0xB8 Star Coin flags,
        //   +0x174 course length, +0x1D0 player x position.
        lives_ = std::clamp(int32_t(read32(base + 0x80)), 0, 999);
        coins_ = std::min(read32(base + 0xB0), 9999u);
        score_ = std::min(read32(base + 0xB4), 99999999u);
        star_flags_ = read32(base + 0xB8);
        // Each Star Coin has one byte: 0xFF = not collected, 0x00 = collected.
        // Default 0x00FFFFFF (none), 0x00FFFF00 (first), ..., 0x00000000 (all).
        int stars = 0;
        for (int i = 0; i < 3; ++i)
            if (((star_flags_ >> (i * 8)) & 0xFFu) == 0) ++stars;
        stars_collected_ = stars;

        // Timer: 16-bit remaining time (also mirrored at 0x1649A3F4).
        uint16_t timer = read16(0x15B80D80);
        if (timer > 999) timer = read16(0x1649A3F4);
        timer_ = timer <= 999 ? timer : 0;

        // Course identifier: low byte world (0-8), next byte course.
        const uint32_t level_id = read32(0x16762BF0);
        update_world_label(level_id);
    }

    // Paints clean sky over the game's native top-screen HUD sprites so the
    // free-floating HUD has a clean background. frame_src is the part of
    // frame_tex that covers the whole logical canvas.
    void hide_native_hud(SDL_Renderer *renderer, SDL_Texture *frame_tex, const SDL_FRect &frame_src,
                         int logical_w, int logical_h) const {
        if (!in_level_ || !renderer || !frame_tex || logical_w <= 0 || logical_h <= 0) return;
        const float W = float(logical_w), H = float(logical_h);
        const float left_w = std::min(64.0f, W * 0.25f);
        const float right_w = std::min(90.0f, W * 0.45f);
        const float ch = std::min(34.0f, H * 0.5f);
        const float gap = 2.0f;
        const float ys[4] = {0.0f, ch - 4.0f, ch - 2.0f, ch};
        const float ay[3] = {1.0f, 0.65f, 0.32f};
        SDL_SetTextureColorMod(frame_tex, 255, 255, 255);
        // Left cover: clone clean sky beside it, solid except at the seam and bottom.
        {
            const float xs[4] = {0.0f, left_w - 4.0f, left_w - 2.0f, left_w};
            const float ax[3] = {1.0f, 0.65f, 32.0f / 100.0f};
            for (int j = 0; j < 3; ++j) {
                for (int i = 0; i < 3; ++i) {
                    const float w = xs[i + 1] - xs[i], h = ys[j + 1] - ys[j];
                    if (w <= 0.0f || h <= 0.0f) continue;
                    const float sx0 = std::clamp(left_w + gap + xs[i], 0.0f, std::max(0.0f, W - w));
                    SDL_FRect src{frame_src.x + (sx0 / W) * frame_src.w, frame_src.y + (ys[j] / H) * frame_src.h,
                                  (w / W) * frame_src.w, (h / H) * frame_src.h};
                    SDL_FRect dst{xs[i], ys[j], w, h};
                    SDL_SetTextureAlphaMod(frame_tex, Uint8(std::lround(255.0f * ax[i] * ay[j])));
                    SDL_RenderTexture(renderer, frame_tex, &src, &dst);
                }
            }
        }
        // Right cover: mirror the sky from just left of the native HUD area.
        // The seam matches exactly, so clouds and sky gradients continue
        // naturally instead of making a flat rectangle. Solid across the
        // native clock, with only a 4px feather at the seam and bottom edge.
        {
            const float seam = W - right_w;
            const float xs[4] = {0.0f, 2.0f, 4.0f, right_w};
            const float ax[3] = {0.34f, 0.68f, 1.0f};
            for (int j = 0; j < 3; ++j) {
                for (int i = 0; i < 3; ++i) {
                    const float w = xs[i + 1] - xs[i], h = ys[j + 1] - ys[j];
                    if (w <= 0.0f || h <= 0.0f) continue;
                    const float sl = std::max(0.0f, seam - xs[i + 1]);
                    const float sr = std::min(W, seam - xs[i]);
                    if (sr <= sl) continue;
                    SDL_FRect src{frame_src.x + (sl / W) * frame_src.w, frame_src.y + (ys[j] / H) * frame_src.h,
                                  ((sr - sl) / W) * frame_src.w, (h / H) * frame_src.h};
                    SDL_FRect dst{seam + xs[i], ys[j], w, h};
                    SDL_SetTextureAlphaMod(frame_tex, Uint8(std::lround(255.0f * ax[i] * ay[j])));
                    SDL_RenderTextureRotated(renderer, frame_tex, &src, &dst, 0.0, nullptr, SDL_FLIP_HORIZONTAL);
                }
            }
        }
        SDL_SetTextureAlphaMod(frame_tex, 255);
    }

    // Draws the HUD over the level frame in logical canvas coordinates.
    void render(SDL_Renderer *renderer, int logical_w, int logical_h, int theme_id = 0) {
        (void)theme_id;
        if (!in_level_ || logical_w <= 0 || logical_h <= 0) return;
        ensure_textures(renderer);
        if (!renderer_ || tex_renderer_ != renderer) return;
        const float W = float(logical_w), H = float(logical_h);
        (void)H;
        const Color white{255, 252, 242, 255};
        const Color cream{255, 242, 212, 255};
        const Color border{0, 0, 0, 255}; // solid black border

        // ---- Top-left: lives, coins, Star Coins, world ---------------------
        constexpr float row_step = 15.0f;
        float cy = 13.0f;
        {
            draw_icon(icon_cap_, 8.0f, cy - 7.5f, 20.0f, 15.0f);
            char buf[16];
            std::snprintf(buf, sizeof buf, "x%02d", lives_);
            constexpr float em = 12.8f;
            draw_outlined(menu_font::BUTTON_FONT, button_font_, em, buf, 31.0f,
                          cy + text_cap(menu_font::BUTTON_FONT, em) * 0.5f, white, border);
        }
        cy += row_step;
        {
            draw_icon(icon_coin_, 10.5f, cy - 7.0f, 14.0f, 14.0f);
            char buf[16];
            std::snprintf(buf, sizeof buf, "x%02u", coins_);
            constexpr float em = 12.4f;
            draw_outlined(menu_font::BUTTON_FONT, button_font_, em, buf, 30.5f,
                          cy + text_cap(menu_font::BUTTON_FONT, em) * 0.5f, white, border);
        }
        cy += row_step;
        {
            for (int i = 0; i < 3; ++i) {
                SDL_Texture *icon = (i < stars_collected_) ? star_gold_ : star_empty_;
                draw_icon(icon, 10.5f + float(i) * 15.5f, cy - 7.5f, 15.0f, 15.0f);
            }
        }
        cy += row_step;
        {
            constexpr float world_em = 10.2f;
            draw_outlined(menu_font::BUTTON_FONT, button_font_, world_em, world_text_, 10.5f,
                          cy + text_cap(menu_font::BUTTON_FONT, world_em) * 0.5f, cream, border);
        }

        // ---- Top-right: clock + time remaining, score underneath -----------
        const float right = W - 12.0f;
        {
            char buf[8];
            std::snprintf(buf, sizeof buf, "%03u", timer_);
            constexpr float time_em = 13.4f;
            const float tw = text_width(menu_font::BUTTON_FONT, time_em, buf);
            const float tx = right - tw;
            const float time_cy = 17.0f;
            draw_icon(icon_clock_, tx - 20.0f, time_cy - 8.0f, 16.0f, 16.0f);
            draw_outlined(menu_font::BUTTON_FONT, button_font_, time_em, buf, tx,
                          time_cy + text_cap(menu_font::BUTTON_FONT, time_em) * 0.5f, white, border);
        }
        {
            char buf[16];
            std::snprintf(buf, sizeof buf, "%08u", score_);
            constexpr float score_em = 10.8f;
            const float sw = text_width(menu_font::BUTTON_FONT, score_em, buf);
            const float score_cy = 33.0f;
            draw_outlined(menu_font::BUTTON_FONT, button_font_, score_em, buf, right - sw,
                          score_cy + text_cap(menu_font::BUTTON_FONT, score_em) * 0.5f, cream, border);
        }
    }

private:
    struct Color {
        Uint8 r, g, b, a;
    };
    static constexpr float TEX_SCALE = 10.0f; // texture pixels per logical pixel for icons

    static uint32_t read32(uint32_t addr) { return mem::is_committed(addr) ? mem::read32(addr) : 0; }
    static uint16_t read16(uint32_t addr) {
        const uint32_t word = read32(addr & ~3u);
        return uint16_t((word >> ((addr & 3u) * 8)) & 0xFFFFu);
    }
    void update_world_label(uint32_t id) {
        const int world = int(id & 0xFFu);
        const int course = int((id >> 8) & 0xFFu);
        if ((id >> 24) == 0xFFu || world < 0 || world > 8) {
            std::snprintf(world_text_, sizeof world_text_, "World -");
            return;
        }
        static const char *special[] = {"Mushroom", "Flower", "Star"};
        if (world >= 6)
            std::snprintf(world_text_, sizeof world_text_, "World %s-%d", special[world - 6], course + 1);
        else
            std::snprintf(world_text_, sizeof world_text_, "World %d-%d", world + 1, course + 1);
    }

    static Color mix(Color a, Color b, float t) {
        t = std::clamp(t, 0.0f, 1.0f);
        auto ch = [t](Uint8 x, Uint8 y) { return Uint8(std::lround(float(x) + (float(y) - float(x)) * t)); };
        return {ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b), ch(a.a, b.a)};
    }

    // ---- Texture creation -------------------------------------------------

    SDL_Texture *create_texture(int w, int h, const std::vector<Uint8> &rgba) const {
        if (!tex_renderer_ || w <= 0 || h <= 0) return nullptr;
        SDL_Texture *t =
            SDL_CreateTexture(tex_renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
        if (!t) return nullptr;
        SDL_UpdateTexture(t, nullptr, rgba.data(), w * 4);
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
        return t;
    }

    SDL_Texture *alpha_texture(const menu_font::Font &f) const {
        const size_t count = size_t(f.atlas_w) * size_t(f.atlas_h);
        std::vector<Uint8> rgba(count * 4);
        for (size_t i = 0; i < count; ++i) {
            rgba[i * 4 + 0] = 255;
            rgba[i * 4 + 1] = 255;
            rgba[i * 4 + 2] = 255;
            rgba[i * 4 + 3] = f.pixels[i];
        }
        return create_texture(f.atlas_w, f.atlas_h, rgba);
    }

    // ---- Vector icon helpers (pixel space is logical icon units) ----------

    static void blend_px(std::vector<Uint8> &px, int w, int h, int x, int y, float cov, Color c) {
        if (cov <= 0.0f || x < 0 || y < 0 || x >= w || y >= h) return;
        Uint8 *o = &px[(size_t(y) * size_t(w) + size_t(x)) * 4];
        const float sa = std::clamp(cov, 0.0f, 1.0f) * (float(c.a) / 255.0f);
        const float da = float(o[3]) / 255.0f;
        const float oa = sa + da * (1.0f - sa);
        if (oa <= 0.0001f) return;
        auto ch = [&](int dst, int src) {
            return Uint8(std::lround((float(src) * sa + float(dst) * da * (1.0f - sa)) / oa));
        };
        o[0] = ch(o[0], c.r);
        o[1] = ch(o[1], c.g);
        o[2] = ch(o[2], c.b);
        o[3] = Uint8(std::lround(oa * 255.0f));
    }

    static void circle(std::vector<Uint8> &px, int w, int h, float cx, float cy, float radius, Color c) {
        const float S = TEX_SCALE;
        for (int y = 0; y < h; ++y) {
            const float fy = (float(y) + 0.5f) / S;
            for (int x = 0; x < w; ++x) {
                const float fx = (float(x) + 0.5f) / S;
                const float sd = std::hypot(fx - cx, fy - cy) - radius;
                const float cov = std::clamp(0.5f - sd * S, 0.0f, 1.0f);
                if (cov > 0.0f) blend_px(px, w, h, x, y, cov, c);
            }
        }
    }

    static void ellipse(std::vector<Uint8> &px, int w, int h, float cx, float cy, float rx, float ry, Color c) {
        const float S = TEX_SCALE;
        const float rmin = std::min(rx, ry);
        for (int y = 0; y < h; ++y) {
            const float fy = (float(y) + 0.5f) / S;
            for (int x = 0; x < w; ++x) {
                const float fx = (float(x) + 0.5f) / S;
                const float ux = (fx - cx) / rx, uy = (fy - cy) / ry;
                const float sd = (std::sqrt(ux * ux + uy * uy) - 1.0f) * rmin;
                const float cov = std::clamp(0.5f - sd * S, 0.0f, 1.0f);
                if (cov > 0.0f) blend_px(px, w, h, x, y, cov, c);
            }
        }
    }

    static void rrect(std::vector<Uint8> &px, int w, int h, float cx, float cy, float hw, float hh, float radius,
                      Color c) {
        const float S = TEX_SCALE;
        const float r = std::clamp(radius, 0.0f, std::min(hw, hh));
        for (int y = 0; y < h; ++y) {
            const float fy = (float(y) + 0.5f) / S;
            const float qy = std::abs(fy - cy) - (hh - r);
            for (int x = 0; x < w; ++x) {
                const float fx = (float(x) + 0.5f) / S;
                const float qx = std::abs(fx - cx) - (hw - r);
                const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
                const float sd = std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
                const float cov = std::clamp(0.5f - sd * S, 0.0f, 1.0f);
                if (cov > 0.0f) blend_px(px, w, h, x, y, cov, c);
            }
        }
    }

    static void segment(std::vector<Uint8> &px, int w, int h, float ax, float ay, float bx, float by, float half_w,
                        Color c) {
        const float S = TEX_SCALE;
        const float ex = bx - ax, ey = by - ay;
        const float len2 = ex * ex + ey * ey + 1e-9f;
        for (int y = 0; y < h; ++y) {
            const float fy = (float(y) + 0.5f) / S;
            for (int x = 0; x < w; ++x) {
                const float fx = (float(x) + 0.5f) / S;
                const float t = std::clamp(((fx - ax) * ex + (fy - ay) * ey) / len2, 0.0f, 1.0f);
                const float sd = std::hypot(fx - (ax + ex * t), fy - (ay + ey * t)) - half_w;
                const float cov = std::clamp(0.5f - sd * S, 0.0f, 1.0f);
                if (cov > 0.0f) blend_px(px, w, h, x, y, cov, c);
            }
        }
    }

    static float sd_polygon(const float *pts, int n, float px, float py) {
        bool inside = false;
        float best = 1e9f;
        for (int i = 0, j = n - 1; i < n; j = i++) {
            const float ax = pts[2 * j], ay = pts[2 * j + 1];
            const float bx = pts[2 * i], by = pts[2 * i + 1];
            const float ex = bx - ax, ey = by - ay;
            const float wx = px - ax, wy = py - ay;
            const float t = std::clamp((wx * ex + wy * ey) / (ex * ex + ey * ey + 1e-9f), 0.0f, 1.0f);
            const float dx = wx - ex * t, dy = wy - ey * t;
            best = std::min(best, dx * dx + dy * dy);
            if (((ay > py) != (by > py)) && (px < (bx - ax) * (py - ay) / (by - ay) + ax)) inside = !inside;
        }
        const float d = std::sqrt(best);
        return inside ? -d : d;
    }

    static void poly(std::vector<Uint8> &px, int w, int h, const float *pts, int n, Color fill, Color border,
                     float border_w) {
        const float S = TEX_SCALE;
        for (int y = 0; y < h; ++y) {
            const float fy = (float(y) + 0.5f) / S;
            for (int x = 0; x < w; ++x) {
                const float fx = (float(x) + 0.5f) / S;
                const float sd = sd_polygon(pts, n, fx, fy);
                const float cov = std::clamp(0.5f - sd * S, 0.0f, 1.0f);
                if (cov <= 0.0f) continue;
                Color c = fill;
                if (border_w > 0.0f) c = mix(border, fill, std::clamp(-sd / border_w, 0.0f, 1.0f));
                blend_px(px, w, h, x, y, cov, c);
            }
        }
    }

    static void star(std::vector<Uint8> &px, int w, int h, float cx, float cy, float outer, float inner, float rot,
                     Color c) {
        float pts[20];
        for (int i = 0; i < 5; ++i) {
            const float a0 = rot + float(i) * 6.2831853f / 5.0f;
            const float a1 = a0 + 3.14159265f / 5.0f;
            pts[i * 4 + 0] = cx + std::cos(a0) * outer;
            pts[i * 4 + 1] = cy + std::sin(a0) * outer;
            pts[i * 4 + 2] = cx + std::cos(a1) * inner;
            pts[i * 4 + 3] = cy + std::sin(a1) * inner;
        }
        Color none{0, 0, 0, 0};
        poly(px, w, h, pts, 10, c, none, 0.0f);
    }

    SDL_Texture *finish_icon(std::vector<Uint8> &px, float lw, float lh) const {
        const int pw = std::max(1, int(std::lround(lw * TEX_SCALE)));
        const int ph = std::max(1, int(std::lround(lh * TEX_SCALE)));
        return create_texture(pw, ph, px);
    }

    // Clean red cap with a bright white badge and a bold red M.
    SDL_Texture *make_cap() const {
        constexpr float W = 20.0f, H = 15.0f;
        const int pw = int(W * TEX_SCALE), ph = int(H * TEX_SCALE);
        std::vector<Uint8> px(size_t(pw) * size_t(ph) * 4, 0);
        const Color edge{60, 16, 12, 255};
        // Brim and domed crown with a strong dark edge.
        ellipse(px, pw, ph, 10.2f, 12.2f, 9.0f, 2.4f, edge);
        ellipse(px, pw, ph, 10.2f, 12.0f, 8.2f, 1.85f, {184, 24, 28, 255});
        ellipse(px, pw, ph, 8.0f, 11.4f, 3.8f, 0.7f, {246, 102, 82, 180});
        ellipse(px, pw, ph, 10.0f, 6.4f, 8.4f, 5.5f, edge);
        ellipse(px, pw, ph, 10.0f, 6.2f, 7.6f, 4.8f, {232, 42, 44, 255});
        ellipse(px, pw, ph, 7.0f, 4.4f, 3.0f, 1.4f, {255, 120, 98, 170});
        // White badge with a thick, clear red M.
        circle(px, pw, ph, 10.0f, 6.6f, 3.55f, edge);
        circle(px, pw, ph, 10.0f, 6.6f, 3.05f, {255, 252, 244, 255});
        const Color red{190, 26, 30, 255};
        segment(px, pw, ph, 8.65f, 8.25f, 8.65f, 5.15f, 0.55f, red);
        segment(px, pw, ph, 11.35f, 8.25f, 11.35f, 5.15f, 0.55f, red);
        segment(px, pw, ph, 8.65f, 5.25f, 10.00f, 7.25f, 0.50f, red);
        segment(px, pw, ph, 11.35f, 5.25f, 10.00f, 7.25f, 0.50f, red);
        return finish_icon(px, W, H);
    }

    // Clean gold coin with a bold embossed star.
    SDL_Texture *make_coin() const {
        constexpr float W = 14.0f, H = 14.0f;
        const int pw = int(W * TEX_SCALE), ph = int(H * TEX_SCALE);
        std::vector<Uint8> px(size_t(pw) * size_t(ph) * 4, 0);
        circle(px, pw, ph, 7.0f, 7.0f, 6.65f, {122, 70, 4, 255});
        circle(px, pw, ph, 7.0f, 7.0f, 5.90f, {255, 196, 26, 255});
        circle(px, pw, ph, 7.0f, 7.0f, 5.15f, {255, 222, 74, 255});
        ellipse(px, pw, ph, 4.7f, 4.0f, 2.1f, 1.1f, {255, 250, 190, 175});
        star(px, pw, ph, 7.0f, 7.25f, 3.85f, 1.65f, -1.5707963f, {176, 100, 4, 255});
        star(px, pw, ph, 6.95f, 7.10f, 3.25f, 1.38f, -1.5707963f, {255, 236, 112, 255});
        return finish_icon(px, W, H);
    }

    SDL_Texture *make_star_coin(Color rim, Color fill, Color inner_ring, Color star_color) const {
        constexpr float W = 15.0f, H = 15.0f;
        const int pw = int(W * TEX_SCALE), ph = int(H * TEX_SCALE);
        std::vector<Uint8> px(size_t(pw) * size_t(ph) * 4, 0);
        circle(px, pw, ph, 7.5f, 7.5f, 7.40f, rim);
        circle(px, pw, ph, 7.5f, 7.5f, 6.55f, fill);
        circle(px, pw, ph, 7.5f, 7.5f, 5.80f, inner_ring);
        ellipse(px, pw, ph, 4.8f, 4.2f, 2.2f, 1.15f, {255, 255, 255, 70});
        // Big bright star so the coin reads clearly at HUD size.
        star(px, pw, ph, 7.5f, 7.6f, 4.75f, 2.10f, -1.5707963f, rim);
        star(px, pw, ph, 7.5f, 7.55f, 4.15f, 1.80f, -1.5707963f, star_color);
        return finish_icon(px, W, H);
    }

    // Clean round clock with a gold rim, white face and two clear hands.
    SDL_Texture *make_clock() const {
        constexpr float W = 16.0f, H = 16.0f;
        const int pw = int(W * TEX_SCALE), ph = int(H * TEX_SCALE);
        std::vector<Uint8> px(size_t(pw) * size_t(ph) * 4, 0);
        const Color edge{52, 32, 18, 255};
        circle(px, pw, ph, 8.0f, 8.0f, 7.15f, edge);
        circle(px, pw, ph, 8.0f, 8.0f, 6.45f, {255, 190, 42, 255});
        circle(px, pw, ph, 8.0f, 8.0f, 5.45f, {255, 253, 246, 255});
        // Small hour ticks at the four main positions keep the dial readable.
        const Color tick{124, 92, 58, 210};
        circle(px, pw, ph, 8.0f, 3.85f, 0.42f, tick);
        circle(px, pw, ph, 8.0f, 12.15f, 0.42f, tick);
        circle(px, pw, ph, 3.85f, 8.0f, 0.42f, tick);
        circle(px, pw, ph, 12.15f, 8.0f, 0.42f, tick);
        const Color hands{48, 32, 22, 255};
        segment(px, pw, ph, 8.0f, 8.0f, 8.0f, 4.65f, 0.46f, hands);
        segment(px, pw, ph, 8.0f, 8.0f, 10.75f, 9.05f, 0.46f, hands);
        circle(px, pw, ph, 8.0f, 8.0f, 0.72f, hands);
        circle(px, pw, ph, 8.0f, 8.0f, 0.28f, {255, 253, 246, 255});
        return finish_icon(px, W, H);
    }

    // ---- Resources --------------------------------------------------------

    void release_tex(SDL_Texture *&t) {
        if (t) SDL_DestroyTexture(t);
        t = nullptr;
    }

    void release_textures() {
        release_tex(icon_cap_);
        release_tex(icon_coin_);
        release_tex(star_empty_);
        release_tex(star_gold_);
        release_tex(icon_clock_);
        release_tex(button_font_);
        renderer_ = nullptr;
        tex_renderer_ = nullptr;
    }

    void ensure_textures(SDL_Renderer *renderer) {
        if (tex_renderer_ == renderer && button_font_ && icon_cap_) {
            renderer_ = renderer;
            return;
        }
        release_textures();
        if (!renderer) return;
        renderer_ = renderer;
        tex_renderer_ = renderer;
        button_font_ = alpha_texture(menu_font::BUTTON_FONT);
        icon_cap_ = make_cap();
        icon_coin_ = make_coin();
        star_empty_ = make_star_coin({52, 58, 68, 255}, {132, 140, 154, 255}, {180, 188, 200, 255},
                                     {236, 240, 248, 255});
        star_gold_ = make_star_coin({124, 70, 4, 255}, {255, 198, 30, 255}, {255, 222, 78, 255},
                                    {255, 252, 236, 255});
        icon_clock_ = make_clock();
    }

    static float text_width(const menu_font::Font &f, float em, const char *text) {
        const float scale = em / float(f.em);
        float w = 0.0f;
        for (const unsigned char *p = reinterpret_cast<const unsigned char *>(text); *p; ++p) {
            if (*p < 32 || *p > 126) continue;
            w += f.glyphs[*p - 32].advance * scale;
        }
        return w;
    }

    static float text_cap(const menu_font::Font &f, float em) {
        return float(f.cap_height) * (em / float(f.em));
    }

    void draw_text(const menu_font::Font &f, SDL_Texture *tex, float em, const char *text, float x,
                   float baseline, Color c) const {
        if (!tex || !renderer_) return;
        const float scale = em / float(f.em);
        SDL_SetTextureColorMod(tex, c.r, c.g, c.b);
        SDL_SetTextureAlphaMod(tex, c.a);
        float pen = x;
        for (const unsigned char *p = reinterpret_cast<const unsigned char *>(text); *p; ++p) {
            if (*p < 32 || *p > 126) continue;
            const menu_font::Glyph &glyph = f.glyphs[*p - 32];
            if (glyph.w > 0 && glyph.h > 0) {
                SDL_FRect src{float(glyph.x), float(glyph.y), float(glyph.w), float(glyph.h)};
                SDL_FRect dst{pen + float(glyph.bearing_x) * scale, baseline + float(glyph.bearing_y) * scale,
                              float(glyph.w) * scale, float(glyph.h) * scale};
                SDL_RenderTexture(renderer_, tex, &src, &dst);
            }
            pen += glyph.advance * scale;
        }
    }

    // White text with a clear black border so bright scenes stay readable.
    void draw_outlined(const menu_font::Font &f, SDL_Texture *tex, float em, const char *text, float x,
                       float baseline, Color fill, Color border) const {
        static constexpr float O[][2] = {{-0.95f, 0.0f}, {0.95f, 0.0f}, {0.0f, -0.95f}, {0.0f, 0.95f},
                                         {-0.68f, -0.68f}, {0.68f, -0.68f}, {-0.68f, 0.68f}, {0.68f, 0.68f}};
        for (const auto &o : O) draw_text(f, tex, em, text, x + o[0], baseline + o[1], border);
        draw_text(f, tex, em, text, x, baseline, fill);
    }

    void draw_icon(SDL_Texture *tex, float x, float y, float w, float h) const {
        if (!tex || !renderer_) return;
        // Black border around the icon silhouette.
        static constexpr float O[][2] = {{-0.9f, 0.0f}, {0.9f, 0.0f}, {0.0f, -0.9f}, {0.0f, 0.9f},
                                         {-0.65f, -0.65f}, {0.65f, -0.65f}, {-0.65f, 0.65f}, {0.65f, 0.65f}};
        SDL_SetTextureColorMod(tex, 0, 0, 0);
        SDL_SetTextureAlphaMod(tex, 255);
        for (const auto &o : O) {
            SDL_FRect edge{x + o[0], y + o[1], w, h};
            SDL_RenderTexture(renderer_, tex, nullptr, &edge);
        }
        SDL_SetTextureColorMod(tex, 255, 255, 255);
        SDL_SetTextureAlphaMod(tex, 255);
        SDL_FRect dst{x, y, w, h};
        SDL_RenderTexture(renderer_, tex, nullptr, &dst);
    }

    // ---- State ------------------------------------------------------------
    SDL_Renderer *renderer_ = nullptr;
    SDL_Renderer *tex_renderer_ = nullptr;
    SDL_Texture *icon_cap_ = nullptr;
    SDL_Texture *icon_coin_ = nullptr;
    SDL_Texture *star_empty_ = nullptr;
    SDL_Texture *star_gold_ = nullptr;
    SDL_Texture *icon_clock_ = nullptr;
    SDL_Texture *button_font_ = nullptr;

    uint16_t scene_ = 0;
    bool in_level_ = false;
    int lives_ = 0;
    uint32_t coins_ = 0;
    uint32_t score_ = 0;
    uint32_t star_flags_ = 0;
    int stars_collected_ = 0;
    uint16_t timer_ = 0;
    char world_text_[32] = "World -";
};

} // namespace frontend
