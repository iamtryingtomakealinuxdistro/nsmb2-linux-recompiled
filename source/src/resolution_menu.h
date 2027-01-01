#pragma once

// In-game menu drawn over the game window with SDL_Renderer.
//
// Esc (keyboard) or Start (controller) opens a menu panel styled like the
// New Super Mario Bros. 2 pause screen: a yellow striped bottom-screen panel in
// a grey metal frame with corner screws, white pill buttons with brown corner
// brackets on the selected row, and smooth anti-aliased Inter text.
// Inside a level the panel is a pause menu and the game thread is stopped until
// it closes. The menu changes the internal resolution scale (up to 8K, 20x =
// 8000x4800; 4K is 10x = 4000x2400 on the 400x240 canvas), the frame rate
// (vsync, software caps or uncapped), an FPS counter, fullscreen and the theme.
//
// Every part is animated: the panel bounces up from below with a fade, the
// title letters pop in one by one and bob, the buttons slide in one after the
// next, the brown selection brackets glide between rows with a pulse, value
// chips bounce when a setting changes, the status badge slides in from the
// side, and the coin counter flips. Closing plays the whole motion backwards.
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "frontend/settings.h"
#include "level_themes.h"
#include "menu_font_data.h"
#include "log.h"
#include "video/pica.h"

namespace frontend {

// Scale presets offered by the menu. 4K and 8K are 10x and 20x the native
// 400x240 top screen (4000x2400 and 8000x4800). They sit right after the lower
// presets so they are easy to reach.
struct ScalePreset {
    int scale;
    const char *label;
};
inline constexpr ScalePreset SCALE_PRESETS[] = {
    {1, "1x"}, {2, "2x"}, {4, "4x"}, {8, "8x"},
    {10, "4K (4000x2400)"}, {20, "8K (8000x4800)"},
};
inline constexpr int SCALE_PRESET_COUNT = int(sizeof(SCALE_PRESETS) / sizeof(SCALE_PRESETS[0]));
inline constexpr int MAX_RESOLUTION_SCALE = 20;

inline const char *scale_label(int scale) {
    for (int i = 0; i < SCALE_PRESET_COUNT; ++i)
        if (SCALE_PRESETS[i].scale == scale) return SCALE_PRESETS[i].label;
    return nullptr;
}

// Frame-rate choices offered by the menu. "Sync" waits for the display's
// refresh; the numbered choices turn vsync off and cap presentation; "Uncapped"
// turns vsync off and adds no software cap.
struct FpsPreset {
    bool vsync;
    int limit; // frames per second when vsync is off; 0 means no software cap
    const char *label;
};
inline constexpr FpsPreset FPS_PRESETS[] = {
    {true, 0, "Sync"}, {false, 30, "30"}, {false, 60, "60"}, {false, 120, "120"},
    {false, 144, "144"}, {false, 240, "240"}, {false, 0, "Uncapped"},
};
inline constexpr int FPS_PRESET_COUNT = int(sizeof(FPS_PRESETS) / sizeof(FPS_PRESETS[0]));
inline int fps_preset_index(const Settings &settings) {
    for (int i = 0; i < FPS_PRESET_COUNT; ++i)
        if (FPS_PRESETS[i].vsync == settings.vsync && FPS_PRESETS[i].limit == settings.fps_limit) return i;
    if (settings.vsync) return 0;
    if (settings.fps_limit == 0) return FPS_PRESET_COUNT - 1;
    // A limit written by hand in settings.ini: use the nearest numbered preset.
    int best = 1, best_diff = 1 << 30;
    for (int i = 1; i < FPS_PRESET_COUNT - 1; ++i) {
        const int diff = FPS_PRESETS[i].limit > settings.fps_limit ? FPS_PRESETS[i].limit - settings.fps_limit
                                                                   : settings.fps_limit - FPS_PRESETS[i].limit;
        if (diff < best_diff) best = i, best_diff = diff;
    }
    return best;
}

class GameMenu {
public:
    GameMenu(SDL_Window *window, SDL_Renderer *renderer, Settings &settings)
        : window_(window), renderer_(renderer), settings_(settings) {}
    ~GameMenu() { release_textures(); }

    // Called with true when the in-level pause menu opens and false when it closes.
    void set_pause(std::function<void(bool)> callback) { pause_ = std::move(callback); }

    bool open() const { return open_; }
    // True while the menu is drawn, including the closing animation.
    bool visible() const { return open_ || closing_; }
    bool fps_dragging() const { return dragging_fps_; }
    // True while the menu needs fresh frames (opening, open, or closing).
    bool animating() const { return open_ || closing_; }
    void set_fps(float fps) { fps_ = fps; }

    // Returns true when the menu used the event.
    bool handle_event(const SDL_Event &e, bool in_level_state) {
        if (e.type == SDL_EVENT_KEY_DOWN) {
            const SDL_Keycode key = e.key.key;
            const SDL_Scancode sc = e.key.scancode;
            const bool up = key == SDLK_UP || key == SDLK_W || sc == SDL_SCANCODE_UP || sc == SDL_SCANCODE_KP_8;
            const bool down =
                key == SDLK_DOWN || key == SDLK_S || sc == SDL_SCANCODE_DOWN || sc == SDL_SCANCODE_KP_2;
            const bool left =
                key == SDLK_LEFT || key == SDLK_A || sc == SDL_SCANCODE_LEFT || sc == SDL_SCANCODE_KP_4;
            const bool right =
                key == SDLK_RIGHT || key == SDLK_D || sc == SDL_SCANCODE_RIGHT || sc == SDL_SCANCODE_KP_6;
            const bool escape = key == SDLK_ESCAPE || sc == SDL_SCANCODE_ESCAPE;
            const bool enter = key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE ||
                              sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER || sc == SDL_SCANCODE_SPACE;
            const bool back = key == SDLK_BACKSPACE || sc == SDL_SCANCODE_BACKSPACE;
            if (e.key.repeat) {
                if (!open_) return false;
                if (up) { move(-1); return true; }
                if (down) { move(1); return true; }
                if (left) { adjust(-1); return true; }
                if (right) { adjust(1); return true; }
                return false;
            }
            if (escape) {
                toggle(in_level_state);
                return true;
            }
            if (!open_) return false;
            if (up) { move(-1); return true; }
            if (down) { move(1); return true; }
            if (left) { adjust(-1); return true; }
            if (right) { adjust(1); return true; }
            if (enter) { activate(); return true; }
            if (back) { close(); return true; }
            return false;
        }
        if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
            if (!(SDL_GetWindowFlags(window_) & SDL_WINDOW_INPUT_FOCUS)) return false;
            if (e.gbutton.button == SDL_GAMEPAD_BUTTON_START) {
                toggle(in_level_state);
                return true;
            }
            if (!open_) return false;
            switch (e.gbutton.button) {
            case SDL_GAMEPAD_BUTTON_SOUTH: activate(); return true; // A
            case SDL_GAMEPAD_BUTTON_EAST: close(); return true;    // B
            default: return false;
            }
        }
        return false;
    }

    // Polling repeat for the controller's d-pad and left stick while the menu is
    // open. Returns true when the selection or a value changed.
    bool tick(SDL_Gamepad *pad) {
        if (!open_ || !pad) {
            pad_dir_ = 0;
            pad_repeat_ = 0;
            return false;
        }
        int v = 0, h = 0;
        const int ay = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY);
        const int ax = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX);
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_UP) || ay < -16000) v -= 1;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_DOWN) || ay > 16000) v += 1;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT) || ax < -16000) h -= 1;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || ax > 16000) h += 1;
        const Uint64 now = SDL_GetTicks();
        const int code = v ? (v < 0 ? 1 : 2) : h ? (h < 0 ? 3 : 4) : 0;
        if (code == 0) {
            pad_dir_ = 0;
            pad_repeat_ = 0;
            return false;
        }
        if (code != pad_dir_) {
            pad_dir_ = code;
            pad_repeat_ = now + 260;
            apply_pad_dir(code);
            return true;
        }
        if (now >= pad_repeat_) {
            pad_repeat_ = now + 90;
            apply_pad_dir(code);
            return true;
        }
        return false;
    }

    // Starts the closing animation. The pause is released when the closing
    // animation ends, so the game cannot run under the sliding panel.
    void close() {
        if (!open_) return;
        open_ = false;
        closing_ = true;
        pad_dir_ = 0;
        pad_repeat_ = 0;
        last_tick_ = SDL_GetTicks();
        LOG("menu: closing");
    }

    // Handles mouse dragging of the floating FPS counter. Returns true when the
    // event belongs to the counter and must not reach the game.
    bool handle_fps_event(const SDL_Event &e, int logical_w, int logical_h) {
        if (logical_w <= 0 || logical_h <= 0) return false;
        if (!settings_.show_fps) {
            dragging_fps_ = false;
            return false;
        }
        auto to_logical = [&](float wx, float wy, float &lx, float &ly) {
            return SDL_RenderCoordinatesFromWindow(renderer_, wx, wy, &lx, &ly);
        };
        if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) {
            if (open_ || closing_) return false;
            float lx = 0.0f, ly = 0.0f;
            if (!to_logical(e.button.x, e.button.y, lx, ly)) return false;
            const FpsBox b = fps_box(float(logical_w), float(logical_h));
            if (lx >= b.x && lx <= b.x + b.w && ly >= b.y && ly <= b.y + b.h) {
                dragging_fps_ = true;
                drag_dx_ = lx - b.x;
                drag_dy_ = ly - b.y;
                return true;
            }
        } else if (e.type == SDL_EVENT_MOUSE_MOTION && dragging_fps_) {
            if (!(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK)) {
                dragging_fps_ = false;
                settings_.save();
                return false;
            }
            float lx = 0.0f, ly = 0.0f;
            if (to_logical(e.motion.x, e.motion.y, lx, ly)) {
                constexpr float w = 62.0f, h = 18.0f;
                const float W = float(logical_w), H = float(logical_h);
                const float cx = std::clamp(lx - drag_dx_ + w * 0.5f, w * 0.5f, std::max(w * 0.5f, W - w * 0.5f));
                const float cy = std::clamp(ly - drag_dy_ + h * 0.5f, h * 0.5f, std::max(h * 0.5f, H - h * 0.5f));
                settings_.fps_x = cx / W;
                settings_.fps_y = cy / H;
            }
            return true;
        } else if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && dragging_fps_) {
            dragging_fps_ = false;
            settings_.save();
            return true;
        }
        return false;
    }

    // Draws the settings panel, or the floating FPS counter when the panel is hidden.
    void render(int logical_w, int logical_h) {
        if (logical_w <= 0 || logical_h <= 0) return;
        const float W = float(logical_w), H = float(logical_h);
        if (!open_ && !closing_) {
            if (settings_.show_fps) draw_fps_overlay(W, H);
            return;
        }
        update_anim();
        if (!open_ && !closing_) {
            if (settings_.show_fps) draw_fps_overlay(W, H);
            return;
        }
        ensure_fonts();
        const Geom g = geometry(W, H);
        ensure_layout(W, H, g);
        const Uint64 now = SDL_GetTicks();
        const float t = clamp01(anim_);
        const float fade = clamp01(t * 2.3f);
        // Bounce in with a small overshoot; ease out while closing.
        const float pe = open_ ? ease_out_back(t) : ease_out_cubic(t);
        const float panel_dy = (1.0f - pe) * 46.0f;

        SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(renderer_, 0, 0, 0, Uint8(std::lround(88.0f * fade)));
        SDL_FRect shade{0.0f, 0.0f, W, H};
        SDL_RenderFillRect(renderer_, &shade);

        // Frame shadow and the yellow striped panel with screws, sliding up in.
        draw_tex(tex_.panel_shadow, g.px - 6.0f, g.py - 6.0f + panel_dy, g.pw + 12.0f, g.ph + 12.0f,
                 Uint8(std::lround(255.0f * fade)));
        draw_tex(tex_.panel, g.px, g.py + panel_dy, g.pw, g.ph, Uint8(std::lround(255.0f * fade)));

        // Game-screen heading: each letter drops in with a pop, then bobs gently.
        static const char *title = "Settings";
        constexpr float title_em = 20.5f;
        const float title_w = text_width(menu_font::BIG_FONT, title_em, title);
        const float title_x0 = std::floor((W - title_w) * 0.5f);
        const float title_base = g.py - 6.5f - (1.0f - pe) * 20.0f;
        {
            float pen = title_x0;
            const float title_scale = title_em / float(menu_font::BIG_FONT.em);
            int index = 0;
            for (const char *cp = title; *cp; ++cp) {
                const unsigned char ch = static_cast<unsigned char>(*cp);
                const menu_font::Glyph &glyph = menu_font::BIG_FONT.glyphs[std::clamp(int(ch) - 32, 0, 94)];
                const float advance = glyph.advance * title_scale;
                if (ch != ' ') {
                    const float ct = clamp01((t - float(index) * 0.03f) / 0.55f);
                    const float ce = open_ ? ease_out_back(ct) : ease_out_cubic(ct);
                    const float cs = 0.72f + 0.28f * ce;
                    const float wave = std::sin(float(now) * 0.0032f - float(index) * 0.55f) * 1.0f;
                    const float cy = title_base + (1.0f - ce) * -16.0f + wave;
                    const float ca = clamp01(ct * 2.2f) * fade;
                    const float em = title_em * cs;
                    const Color fill = alpha_color({255, 228, 78, 255}, ca);
                    // Soft drop shadow: keeps the gold title readable without a
                    // jagged multi-direction outline around the smooth letters.
                    const Color shadow = alpha_color({73, 41, 9, 255}, ca * 0.65f);
                    const std::string letter(1, char(ch));
                    draw_text(menu_font::BIG_FONT, tex_.big_font, em, letter, pen + 0.8f * cs,
                              cy + 1.3f * cs, shadow);
                    draw_text(menu_font::BIG_FONT, tex_.big_font, em, letter, pen, cy, fill);
                }
                pen += advance;
                ++index;
            }
        }

        // Dark counter plate in the top-right corner (PAUSED / OVERLAY).
        const bool paused = in_level_;
        const char *badge = paused ? "PAUSED" : "OVERLAY";
        const float badge_x = g.px + g.pw - 6.0f - g.badge_w;
        const float badge_y = g.py - 22.0f;
        {
            const float bt = open_ ? clamp01((t - 0.06f) / 0.5f) : clamp01(t / 0.8f);
            const float be = open_ ? ease_out_back(bt) : ease_out_cubic(bt);
            const float ba = clamp01(bt * 1.6f) * fade;
            const float bx = badge_x + (1.0f - be) * 26.0f;
            const float by = badge_y - (1.0f - be) * 12.0f + std::sin(float(now) * 0.003f) * 0.6f;
            draw_tex(tex_.badge, bx, by, g.badge_w, g.badge_h, Uint8(std::lround(255.0f * ba)));
            constexpr float badge_em = 9.2f;
            const float badge_tw = text_width(menu_font::BUTTON_FONT, badge_em, badge);
            draw_text(menu_font::BUTTON_FONT, tex_.button_font, badge_em, badge,
                      bx + (g.badge_w - badge_tw) * 0.5f,
                      by + g.badge_h * 0.5f + text_cap(menu_font::BUTTON_FONT, badge_em) * 0.5f,
                      alpha_color({255, 226, 64, 255}, ba));
        }

        // Buttons: staggered slide-in from the right, plus value-chip bounce.
        constexpr float label_em = 11.5f;
        const float label_cap = text_cap(menu_font::BUTTON_FONT, label_em);
        struct RowAnim {
            float dx, dy, alpha;
        };
        RowAnim rows[ROW_COUNT];
        {
            constexpr float stagger = 0.034f;
            const float span = 1.0f - float(ROW_COUNT - 1) * stagger;
            for (int i = 0; i < ROW_COUNT; ++i) {
                const float rt = clamp01((t - float(i) * stagger) / span);
                const float re = open_ ? ease_out_back(rt) : ease_out_cubic(rt);
                rows[i].dx = (1.0f - re) * 32.0f;
                rows[i].dy = panel_dy + (1.0f - re) * 8.0f;
                rows[i].alpha = clamp01(rt * 2.5f) * fade;
            }
        }

        // Shadow and white pill for every row first, so the gliding highlight
        // can pass between the selected rows without seams.
        for (int i = 0; i < ROW_COUNT; ++i) {
            const RowAnim &ra = rows[i];
            const float x = g.row_x + ra.dx;
            const float y = g.rows_y + float(i) * g.pitch + ra.dy;
            const Uint8 a = Uint8(std::lround(255.0f * ra.alpha));
            draw_tex(tex_.row_shadow, x - 2.4f, y - 1.0f, g.row_w + 4.8f, g.row_h + 4.8f, a);
            draw_tex(tex_.row_base, x, y, g.row_w, g.row_h, a);
        }

        // Selected row highlight and brown corner brackets: they glide from row
        // to row and pop outward whenever the selection moves.
        const RowAnim &sra = rows[selected_];
        const float half = g.row_h * 0.5f;
        const float sel_x = g.row_x + sra.dx;
        const float sel_y = g.rows_y + bracket_pos_ * g.pitch + sra.dy;
        const Uint8 sel_a = Uint8(std::lround(255.0f * sra.alpha));
        draw_tex(tex_.row_sel, sel_x, sel_y, g.row_w, g.row_h, sel_a);
        {
            // Four separate corner brackets around the button, as on NSMB2 buttons.
            const float pulse = 1.0f + 0.028f * std::sin(float(now) * 0.006f) + 0.20f * sel_pulse_;
            const float bsize = 26.0f * pulse;
            constexpr float inset = 6.5f;
            const Color tint = alpha_color({126, 77, 15, 255}, sra.alpha);
            const float lx = sel_x + inset, rx = sel_x + g.row_w - inset;
            const float ty = sel_y + inset, by = sel_y + g.row_h - inset;
            draw_tex_rot(tex_.bracket, lx, ty, bsize, 0.0, tint);
            draw_tex_rot(tex_.bracket, rx, ty, bsize, 90.0, tint);
            draw_tex_rot(tex_.bracket, rx, by, bsize, 180.0, tint);
            draw_tex_rot(tex_.bracket, lx, by, bsize, 270.0, tint);
        }

        // Labels and value pills, drawn above the highlight.
        for (int i = 0; i < ROW_COUNT; ++i) {
            const RowAnim &ra = rows[i];
            const float x = g.row_x + ra.dx;
            const float y = g.rows_y + float(i) * g.pitch + ra.dy;
            const bool sel = (i == selected_);
            const float bounce = sel ? std::sin(float(now) * 0.0045f) * 0.7f : 0.0f;
            const float center_y = y + half;
            const float label_a = ra.alpha;
            const std::string value = row_value(i);
            // Deep warm brown on the white pill, a little brighter on the selected row.
            const Color label_color = sel ? Color{164, 78, 0, 255} : Color{76, 48, 16, 255};
            const std::string label = row_label(i);
            const float label_w = text_width(menu_font::BUTTON_FONT, label_em, label);
            if (value.empty()) {
                // Resume: centered button text, like Continue in NSMB2.
                draw_text(menu_font::BUTTON_FONT, tex_.button_font, label_em, label,
                          x + (g.row_w - label_w) * 0.5f, center_y + label_cap * 0.5f + bounce,
                          alpha_color(label_color, label_a));
                continue;
            }
            draw_text(menu_font::BUTTON_FONT, tex_.button_font, label_em, label, x + 16.0f,
                      center_y + label_cap * 0.5f + bounce, alpha_color(label_color, label_a));

            const bool off = (i == ROW_FPS_COUNTER && !settings_.show_fps) ||
                             (i == ROW_FULLSCREEN && !settings_.fullscreen);
            constexpr float value_em = 9.2f;
            const float value_w = text_width(menu_font::BUTTON_FONT, value_em, value);
            const float chip_w0 = std::max(28.0f, value_w + 16.0f);
            constexpr float chip_h0 = 16.0f;
            const float pulse = (i == value_pulse_row_) ? value_pulse_ : 0.0f;
            float cs = 1.0f;
            if (sel) cs += 0.012f * std::sin(float(now) * 0.0055f);
            if (sel) cs += 0.07f * sel_pulse_;
            cs += 0.15f * pulse;
            const float chip_w = chip_w0 * cs;
            const float chip_h = chip_h0 * cs;
            const float chip_cx = x + g.row_w - 9.0f - chip_w0 * 0.5f;
            const float chip_cy = center_y - 1.8f * pulse;
            if (pulse > 0.01f) {
                // Soft orange flash that spreads out as a value changes.
                const float halo_s = cs * 1.22f;
                const float halo_w = chip_w0 * halo_s, halo_h = chip_h0 * halo_s;
                draw_pill(tex_.pill_orange, 96.0f, chip_cx - halo_w * 0.5f, chip_cy - halo_h * 0.5f, halo_w,
                          halo_h, Uint8(std::lround(110.0f * pulse * label_a)));
            }
            draw_pill(off ? tex_.pill_grey : tex_.pill_orange, 96.0f, chip_cx - chip_w * 0.5f,
                      chip_cy - chip_h * 0.5f, chip_w, chip_h,
                      Uint8(std::lround(255.0f * label_a)));
            draw_text(menu_font::BUTTON_FONT, tex_.button_font, value_em, value,
                      chip_cx - value_w * 0.5f,
                      chip_cy + text_cap(menu_font::BUTTON_FONT, value_em) * 0.5f,
                      alpha_color({255, 251, 238, 255}, label_a));
        }

        // Footer: key help, live FPS counter plate and the 60 FPS note slide up too.
        const float ft = open_ ? clamp01((t - 0.16f) / 0.72f) : clamp01((t - 0.12f) / 0.80f);
        const float fe = open_ ? ease_out_back(ft) : ease_out_cubic(ft);
        const float fdy = panel_dy + (1.0f - fe) * 12.0f;
        const float fa = clamp01(ft * 2.2f) * fade;
        const float help_alpha = fa;
        static const char *help = "Up/Down Select  Left/Right Change  Enter/A Apply  Esc/B Close";
        constexpr float help_em = 8.6f;
        const float help_w = text_width(menu_font::SMALL_FONT, help_em, help);
        draw_text(menu_font::SMALL_FONT, tex_.small_font, help_em, help, std::floor((W - help_w) * 0.5f),
                  g.py + g.ph - 42.0f + fdy, alpha_color({104, 72, 20, 255}, help_alpha));

        const float chip_y = g.py + g.ph - 34.0f + fdy;
        const float footer_center = chip_y + 8.0f;
        const float footer_dx = -(1.0f - fe) * 22.0f;
        draw_tex(tex_.fps_chip, g.row_x + footer_dx, chip_y, 78.0f, 16.0f,
                 Uint8(std::lround(255.0f * fa)));
        {
            const float cw = 2.0f + 8.0f * std::abs(std::cos(float(now) * 0.0045f));
            draw_tex(tex_.coin, g.row_x + footer_dx + 12.0f - cw * 0.5f, chip_y + 3.0f, cw, 10.0f,
                     Uint8(std::lround(255.0f * fa)));
        }
        char fps_text[40];
        if (fps_ > 0.05f) std::snprintf(fps_text, sizeof fps_text, "%.1f FPS", fps_);
        else std::snprintf(fps_text, sizeof fps_text, "Measuring");
        constexpr float fps_em = 9.4f;
        draw_text(menu_font::BUTTON_FONT, tex_.button_font, fps_em, fps_text, g.row_x + footer_dx + 19.0f,
                  footer_center + text_cap(menu_font::BUTTON_FONT, fps_em) * 0.5f,
                  alpha_color({255, 226, 64, 255}, fa));
        static const char *note = "Game runs at ~60 FPS max";
        constexpr float note_em = 8.2f;
        const float note_w = text_width(menu_font::SMALL_FONT, note_em, note);
        const float note_dx = (1.0f - fe) * 22.0f;
        draw_text(menu_font::SMALL_FONT, tex_.small_font, note_em, note, g.row_x + g.row_w - note_w + note_dx,
                  footer_center + text_cap(menu_font::SMALL_FONT, note_em) * 0.5f,
                  alpha_color({104, 72, 20, 255}, help_alpha));
    }

private:
    enum Row : int { ROW_RESOLUTION, ROW_FPS, ROW_FPS_COUNTER, ROW_FULLSCREEN, ROW_THEME, ROW_RESUME, ROW_COUNT };

    static constexpr float TEX_SCALE = 2.0f; // texture pixels per logical pixel
    static constexpr float OPEN_TIME = 0.36f;  // seconds
    static constexpr float CLOSE_TIME = 0.24f; // seconds

    struct Color {
        Uint8 r, g, b, a;
    };
    struct Geom {
        float pw, ph, px, py, row_x, row_w, row_h, pitch, rows_y, badge_w, badge_h;
    };
    struct MenuTextures {
        bool fonts_ready = false;
        SDL_Texture *big_font = nullptr, *button_font = nullptr, *small_font = nullptr;
        SDL_Texture *coin = nullptr;
        int layout_w = -1, layout_h = -1;
        SDL_Texture *panel_shadow = nullptr, *panel = nullptr;
        SDL_Texture *row_shadow = nullptr, *row_base = nullptr, *row_sel = nullptr, *bracket = nullptr;
        SDL_Texture *pill_orange = nullptr, *pill_grey = nullptr;
        SDL_Texture *badge = nullptr, *fps_chip = nullptr;
    };

    static float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }
    static float ease_out_cubic(float v) {
        v = clamp01(v);
        const float u = 1.0f - v;
        return 1.0f - u * u * u;
    }
    static float ease_out_back(float v) {
        v = clamp01(v);
        constexpr float c1 = 1.70158f;
        constexpr float c3 = c1 + 1.0f;
        const float u = v - 1.0f;
        return 1.0f + c3 * u * u * u + c1 * u * u;
    }
    static Color alpha_color(Color c, float mul) {
        c.a = Uint8(std::lround(float(c.a) * clamp01(mul)));
        return c;
    }

    static Color mix(Color a, Color b, float t) {
        t = std::clamp(t, 0.0f, 1.0f);
        auto ch = [t](Uint8 x, Uint8 y) { return Uint8(std::lround(float(x) + (float(y) - float(x)) * t)); };
        return {ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b), ch(a.a, b.a)};
    }

    static Geom geometry(float W, float H) {
        Geom g{};
        g.pw = std::min(W - 20.0f, 356.0f);
        g.ph = std::clamp(H - 36.0f, 140.0f, 204.0f);
        if (g.pw < 220.0f) g.pw = std::max(W - 8.0f, 100.0f);
        g.px = std::floor((W - g.pw) * 0.5f);
        g.py = std::max(30.0f, std::floor((H - g.ph) * 0.5f));
        g.row_x = g.px + 18.0f;
        g.row_w = g.pw - 36.0f;
        g.row_h = 20.0f;
        g.pitch = 23.0f;
        g.rows_y = g.py + 12.0f;
        g.badge_w = 60.0f;
        g.badge_h = 15.0f;
        return g;
    }

    void update_anim() {
        const Uint64 now = SDL_GetTicks();
        float dt = last_tick_ ? float(now - last_tick_) / 1000.0f : 1.0f / 60.0f;
        last_tick_ = now;
        dt = std::clamp(dt, 0.0f, 0.05f);
        if (open_) {
            anim_ = std::min(1.0f, anim_ + dt / OPEN_TIME);
        } else if (closing_) {
            anim_ = std::max(0.0f, anim_ - dt / CLOSE_TIME);
            if (anim_ <= 0.0f) {
                closing_ = false;
                const bool release_pause = in_level_;
                in_level_ = false;
                if (release_pause && pause_) pause_(false);
            }
        }
        const float diff = float(selected_) - bracket_pos_;
        bracket_pos_ += diff * (1.0f - std::exp(-18.0f * dt));
        if (std::abs(float(selected_) - bracket_pos_) < 0.002f) bracket_pos_ = float(selected_);
        value_pulse_ = std::max(0.0f, value_pulse_ - dt * 4.2f);
        sel_pulse_ = std::max(0.0f, sel_pulse_ - dt * 4.6f);
    }

    static void drop(SDL_Texture *&t) {
        if (t) SDL_DestroyTexture(t);
        t = nullptr;
    }

    void drop_layout() {
        drop(tex_.panel_shadow);
        drop(tex_.panel);
        drop(tex_.row_shadow);
        drop(tex_.row_base);
        drop(tex_.row_sel);
        drop(tex_.bracket);
        drop(tex_.pill_orange);
        drop(tex_.pill_grey);
        drop(tex_.badge);
        drop(tex_.fps_chip);
    }

    void release_textures() {
        drop_layout();
        drop(tex_.big_font);
        drop(tex_.button_font);
        drop(tex_.small_font);
        drop(tex_.coin);
    }

    SDL_Texture *create_texture(int w, int h, const std::vector<Uint8> &rgba) const {
        if (!renderer_ || w <= 0 || h <= 0) return nullptr;
        SDL_Texture *t = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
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

    // Anti-aliased rounded rectangle with a top-to-bottom gradient and optional border.
    SDL_Texture *round_texture(float w, float h, float radius, Color top, Color bottom, float border = 0.0f,
                               Color border_top = {0, 0, 0, 0}, Color border_bottom = {0, 0, 0, 0}) const {
        const int pw = std::max(1, int(std::lround(w * TEX_SCALE)));
        const int ph = std::max(1, int(std::lround(h * TEX_SCALE)));
        std::vector<Uint8> px(size_t(pw) * size_t(ph) * 4, 0);
        const float S = TEX_SCALE, cx = w * 0.5f, cy = h * 0.5f;
        const float r = std::clamp(radius, 0.0f, std::min(cx, cy));
        for (int j = 0; j < ph; ++j) {
            const float y = (float(j) + 0.5f) / S;
            const float qy = std::abs(y - cy) - (cy - r);
            for (int i = 0; i < pw; ++i) {
                const float x = (float(i) + 0.5f) / S;
                const float qx = std::abs(x - cx) - (cx - r);
                const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
                const float d = std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
                const float cov = std::clamp(0.5f - d * S, 0.0f, 1.0f);
                if (cov <= 0.0f) continue;
                const float t = y / h;
                Color c = mix(top, bottom, t);
                if (border > 0.0f) {
                    const float bm = std::clamp((d + border) * S + 0.5f, 0.0f, 1.0f);
                    c = mix(c, mix(border_top, border_bottom, t), bm);
                }
                Uint8 *o = &px[(size_t(j) * pw + i) * 4];
                o[0] = c.r;
                o[1] = c.g;
                o[2] = c.b;
                o[3] = Uint8(std::lround(float(c.a) * cov));
            }
        }
        return create_texture(pw, ph, px);
    }

    // Soft outer glow or drop shadow around a rounded rectangle.
    SDL_Texture *glow_texture(float w, float h, float radius, float spread, Color color) const {
        const float tw = w + spread * 2.0f, th = h + spread * 2.0f;
        const int pw = std::max(1, int(std::lround(tw * TEX_SCALE)));
        const int ph = std::max(1, int(std::lround(th * TEX_SCALE)));
        std::vector<Uint8> px(size_t(pw) * size_t(ph) * 4, 0);
        const float S = TEX_SCALE, cx = tw * 0.5f, cy = th * 0.5f;
        const float r = std::clamp(radius, 0.0f, std::min(w, h) * 0.5f);
        for (int j = 0; j < ph; ++j) {
            const float y = (float(j) + 0.5f) / S;
            const float qy = std::abs(y - cy) - (h * 0.5f - r);
            for (int i = 0; i < pw; ++i) {
                const float x = (float(i) + 0.5f) / S;
                const float qx = std::abs(x - cx) - (w * 0.5f - r);
                const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
                const float d = std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
                const float f = std::clamp(1.0f - d / spread, 0.0f, 1.0f);
                const float a = float(color.a) * f * f;
                if (a <= 0.0f) continue;
                Uint8 *o = &px[(size_t(j) * pw + i) * 4];
                o[0] = color.r;
                o[1] = color.g;
                o[2] = color.b;
                o[3] = Uint8(std::lround(std::min(a, 255.0f)));
            }
        }
        return create_texture(pw, ph, px);
    }

    // Yellow diagonal-striped panel inside a grey metal frame with four screws.
    SDL_Texture *paper_panel_texture(float w, float h) const {
        const int pw = std::max(1, int(std::lround(w * TEX_SCALE)));
        const int ph = std::max(1, int(std::lround(h * TEX_SCALE)));
        std::vector<Uint8> px(size_t(pw) * size_t(ph) * 4, 0);
        const float S = TEX_SCALE, cx = w * 0.5f, cy = h * 0.5f;
        const float R = 12.0f, frame = 6.5f, iR = 8.0f;
        const float iw = cx - frame, ih = cy - frame;
        const float rivets[4][2] = {{12.5f, 12.5f}, {w - 12.5f, 12.5f}, {12.5f, h - 12.5f}, {w - 12.5f, h - 12.5f}};
        for (int j = 0; j < ph; ++j) {
            const float fy = (float(j) + 0.5f) / S;
            const float oy = std::abs(fy - cy) - (cy - R);
            for (int i = 0; i < pw; ++i) {
                const float fx = (float(i) + 0.5f) / S;
                const float ox = std::abs(fx - cx) - (cx - R);
                const float d_outer = std::sqrt(std::max(ox, 0.0f) * std::max(ox, 0.0f) +
                                               std::max(oy, 0.0f) * std::max(oy, 0.0f)) +
                                      std::min(std::max(ox, oy), 0.0f) - R;
                const float cov = std::clamp(0.5f - d_outer * S, 0.0f, 1.0f);
                if (cov <= 0.0f) continue;
                const float qx = std::abs(fx - cx) - (iw - iR);
                const float qy = std::abs(fy - cy) - (ih - iR);
                const float d_in = std::sqrt(std::max(qx, 0.0f) * std::max(qx, 0.0f) +
                                            std::max(qy, 0.0f) * std::max(qy, 0.0f)) +
                                   std::min(std::max(qx, qy), 0.0f) - iR;
                Color c;
                if (d_in > 0.0f) {
                    // Grey metal frame: gradient, dark outer rim, light inner bevel.
                    c = mix({186, 186, 178, 255}, {124, 124, 118, 255}, std::clamp(fy / h, 0.0f, 1.0f));
                    const float rim = std::clamp((d_outer + 1.7f) / 1.7f, 0.0f, 1.0f);
                    c = mix(c, {70, 70, 65, 255}, rim * 0.82f);
                    const float bevel = std::clamp(1.0f - d_in / 1.4f, 0.0f, 1.0f);
                    c = mix(c, {228, 228, 220, 255}, bevel * 0.62f);
                } else {
                    // Bright yellow paper with diagonal stripes and a soft inner shadow.
                    const float diag = (fx + fy) * (1.0f / 16.0f);
                    const float band = diag - std::floor(diag);
                    c = band < 0.5f ? Color{255, 226, 36, 255} : Color{255, 238, 96, 255};
                    const float grad = std::clamp(1.0f - fy / h, 0.0f, 1.0f);
                    c = mix(c, {255, 246, 160, 255}, grad * 0.10f);
                    const float edge = std::clamp((d_in + 2.6f) / 2.6f, 0.0f, 1.0f);
                    c = mix(c, {206, 159, 6, 255}, edge * 0.55f);
                    for (const auto &rv : rivets) {
                        const float dx = fx - rv[0], dy = fy - rv[1];
                        const float rr = std::sqrt(dx * dx + dy * dy);
                        if (rr >= 2.6f) continue;
                        const float rc = std::clamp((2.6f - rr) * S, 0.0f, 1.0f);
                        Color sc = mix({120, 120, 113, 255}, {58, 58, 54, 255},
                                       std::clamp((fy - rv[1] + 2.6f) / 5.2f, 0.0f, 1.0f));
                        const float hl = std::sqrt((dx + 0.55f) * (dx + 0.55f) + (dy + 0.55f) * (dy + 0.55f));
                        if (hl < 1.1f) sc = mix(sc, {212, 212, 204, 255}, std::clamp((1.1f - hl) * S, 0.0f, 1.0f) * 0.85f);
                        c = mix(c, sc, rc);
                    }
                }
                Uint8 *o = &px[(size_t(j) * pw + i) * 4];
                o[0] = c.r;
                o[1] = c.g;
                o[2] = c.b;
                o[3] = Uint8(std::lround(cov * 255.0f));
            }
        }
        return create_texture(pw, ph, px);
    }

    // White quarter-ring used as a brown corner bracket around the selected button.
    SDL_Texture *bracket_texture() const {
        constexpr float SZ = 32.0f;
        const int pw = int(SZ * TEX_SCALE), ph = int(SZ * TEX_SCALE);
        std::vector<Uint8> px(size_t(pw) * size_t(ph) * 4, 0);
        const float S = TEX_SCALE, c = SZ * 0.5f, R = 12.6f, T = 2.4f;
        for (int j = 0; j < ph; ++j) {
            const float fy = (float(j) + 0.5f) / S, dy = fy - c;
            for (int i = 0; i < pw; ++i) {
                const float fx = (float(i) + 0.5f) / S, dx = fx - c;
                float a = 0.0f;
                if (dx <= 0.0f && dy <= 0.0f) {
                    const float r = std::sqrt(dx * dx + dy * dy);
                    a = std::clamp((T - std::abs(r - R)) * S + 0.5f, 0.0f, 1.0f);
                } else {
                    // Rounded stroke ends at (-R, 0) and (0, -R).
                    const float d1 = std::sqrt((dx + R) * (dx + R) + dy * dy);
                    const float d2 = std::sqrt(dx * dx + (dy + R) * (dy + R));
                    a = std::clamp((T - std::min(d1, d2)) * S + 0.5f, 0.0f, 1.0f);
                }
                if (a <= 0.0f) continue;
                Uint8 *o = &px[(size_t(j) * pw + i) * 4];
                o[0] = o[1] = o[2] = 255;
                o[3] = Uint8(std::lround(a * 255.0f));
            }
        }
        return create_texture(pw, ph, px);
    }

    // Small gold coin icon used in the dark counter plates.
    SDL_Texture *coin_texture() const {
        constexpr int SZ = 12;
        const int pw = SZ * int(TEX_SCALE), ph = SZ * int(TEX_SCALE);
        std::vector<Uint8> px(size_t(pw) * size_t(ph) * 4, 0);
        const float S = TEX_SCALE, c = SZ * 0.5f;
        for (int j = 0; j < ph; ++j) {
            const float fy = (float(j) + 0.5f) / S;
            for (int i = 0; i < pw; ++i) {
                const float fx = (float(i) + 0.5f) / S;
                const float dx = fx - c, dy = fy - c;
                const float r = std::sqrt(dx * dx + dy * dy);
                if (r > 5.0f) continue;
                const float cov = std::clamp((5.0f - r) * S, 0.0f, 1.0f);
                Color col = mix({255, 224, 70, 255}, {244, 160, 6, 255}, std::clamp((dy + 4.0f) / 8.0f, 0.0f, 1.0f));
                if (r > 4.0f) col = mix(col, {150, 92, 4, 255}, 0.85f);
                const float hr = std::sqrt((dx + 1.4f) * (dx + 1.4f) + (dy + 1.5f) * (dy + 1.5f));
                if (hr < 1.5f) col = mix(col, {255, 250, 200, 255}, std::clamp((1.5f - hr) * S, 0.0f, 1.0f) * 0.85f);
                Uint8 *o = &px[(size_t(j) * pw + i) * 4];
                o[0] = col.r;
                o[1] = col.g;
                o[2] = col.b;
                o[3] = Uint8(std::lround(cov * 255.0f));
            }
        }
        return create_texture(pw, ph, px);
    }

    void ensure_fonts() {
        if (tex_.fonts_ready) return;
        tex_.big_font = alpha_texture(menu_font::BIG_FONT);
        tex_.button_font = alpha_texture(menu_font::BUTTON_FONT);
        tex_.small_font = alpha_texture(menu_font::SMALL_FONT);
        tex_.coin = coin_texture();
        tex_.fonts_ready = true;
    }

    void ensure_layout(float W, float H, const Geom &g) {
        if (tex_.layout_w == int(W) && tex_.layout_h == int(H)) return;
        drop_layout();
        tex_.layout_w = int(W);
        tex_.layout_h = int(H);
        const float half = g.row_h * 0.5f;
        tex_.panel_shadow = glow_texture(g.pw, g.ph, 13.0f, 6.0f, {0, 0, 0, 150});
        tex_.panel = paper_panel_texture(g.pw, g.ph);
        tex_.row_shadow = glow_texture(g.row_w, g.row_h, half, 2.4f, {40, 34, 22, 120});
        tex_.row_base = round_texture(g.row_w, g.row_h, half, {255, 255, 255, 255}, {238, 240, 245, 255},
                                      1.6f, {199, 203, 211, 255}, {133, 138, 148, 255});
        tex_.row_sel = round_texture(g.row_w, g.row_h, half, {255, 255, 252, 255}, {247, 244, 232, 255},
                                     1.6f, {199, 193, 178, 255}, {142, 124, 88, 255});
        tex_.bracket = bracket_texture();
        tex_.pill_orange = round_texture(96.0f, 16.0f, 8.0f, {255, 174, 40, 255}, {238, 102, 0, 255}, 1.1f,
                                         {255, 214, 125, 255}, {196, 76, 0, 255});
        tex_.pill_grey = round_texture(96.0f, 16.0f, 8.0f, {203, 203, 196, 255}, {150, 150, 143, 255}, 1.1f,
                                       {232, 232, 226, 255}, {110, 110, 104, 255});
        tex_.badge = round_texture(g.badge_w, g.badge_h, g.badge_h * 0.5f, {62, 54, 44, 255}, {27, 22, 17, 255},
                                   1.0f, {152, 134, 104, 255}, {74, 64, 50, 255});
        tex_.fps_chip = round_texture(78.0f, 16.0f, 8.0f, {48, 41, 32, 255}, {20, 17, 13, 255}, 1.0f,
                                      {133, 117, 90, 255}, {64, 55, 42, 255});
    }

    void draw_tex(SDL_Texture *t, float x, float y, float w, float h, Uint8 alpha = 255,
                  Color tint = {255, 255, 255, 255}) const {
        if (!t) return;
        SDL_SetTextureColorMod(t, tint.r, tint.g, tint.b);
        SDL_SetTextureAlphaMod(t, Uint8(std::lround(float(alpha) * float(tint.a) / 255.0f)));
        SDL_FRect dst{x, y, w, h};
        SDL_RenderTexture(renderer_, t, nullptr, &dst);
    }

    void draw_tex_rot(SDL_Texture *t, float cx, float cy, float size, double angle, Color tint) const {
        if (!t) return;
        SDL_SetTextureColorMod(t, tint.r, tint.g, tint.b);
        SDL_SetTextureAlphaMod(t, tint.a);
        SDL_FRect dst{cx - size * 0.5f, cy - size * 0.5f, size, size};
        SDL_RenderTextureRotated(renderer_, t, nullptr, &dst, angle, nullptr, SDL_FLIP_NONE);
    }

    // Draws a pill texture at any size by stretching only its flat middle
    // section. The pill atlas is always 16 logical pixels tall with 8-pixel
    // caps, so source slices stay fixed and only the destination stretches:
    // a pulsing chip or halo never samples outside the texture.
    void draw_pill(SDL_Texture *t, float tex_w, float x, float y, float w, float h, Uint8 alpha = 255) const {
        if (!t || alpha == 0) return;
        SDL_SetTextureColorMod(t, 255, 255, 255);
        SDL_SetTextureAlphaMod(t, alpha);
        const float S = TEX_SCALE;
        constexpr float src_h = 16.0f;
        const float hpx = src_h * S;
        const float src_cap = src_h * 0.5f * S;
        SDL_FRect sl{0.0f, 0.0f, src_cap, hpx};
        SDL_FRect sm{src_cap, 0.0f, (tex_w - src_h) * S, hpx};
        SDL_FRect sr{(tex_w - src_h * 0.5f) * S, 0.0f, src_cap, hpx};
        const float cap = h * 0.5f;
        SDL_FRect dl{x, y, cap, h};
        SDL_FRect dm{x + cap, y, w - cap * 2.0f, h};
        SDL_FRect dr{x + w - cap, y, cap, h};
        SDL_RenderTexture(renderer_, t, &sl, &dl);
        SDL_RenderTexture(renderer_, t, &sm, &dm);
        SDL_RenderTexture(renderer_, t, &sr, &dr);
    }

    static float text_width(const menu_font::Font &f, float em, const std::string &text) {
        const float scale = em / float(f.em);
        float w = 0.0f;
        for (unsigned char ch : text) {
            if (ch < 32 || ch > 126) continue;
            w += f.glyphs[ch - 32].advance * scale;
        }
        return w;
    }

    static float text_cap(const menu_font::Font &f, float em) {
        return float(f.cap_height) * (em / float(f.em));
    }

    void draw_text(const menu_font::Font &f, SDL_Texture *tex, float em, const std::string &text, float x,
                   float baseline, Color c) const {
        if (!tex) return;
        const float scale = em / float(f.em);
        SDL_SetTextureColorMod(tex, c.r, c.g, c.b);
        SDL_SetTextureAlphaMod(tex, c.a);
        float pen = x;
        for (unsigned char ch : text) {
            if (ch < 32 || ch > 126) continue;
            const menu_font::Glyph &g = f.glyphs[ch - 32];
            if (g.w > 0 && g.h > 0) {
                SDL_FRect src{float(g.x), float(g.y), float(g.w), float(g.h)};
                SDL_FRect dst{pen + float(g.bearing_x) * scale, baseline + float(g.bearing_y) * scale,
                              float(g.w) * scale, float(g.h) * scale};
                SDL_RenderTexture(renderer_, tex, &src, &dst);
            }
            pen += g.advance * scale;
        }
    }

    struct FpsBox {
        float x, y, w, h;
    };

    FpsBox fps_box(float W, float H) const {
        constexpr float w = 62.0f, h = 18.0f;
        const float cx = std::clamp(std::clamp(settings_.fps_x, 0.0f, 1.0f) * W, w * 0.5f,
                                    std::max(w * 0.5f, W - w * 0.5f));
        const float cy = std::clamp(std::clamp(settings_.fps_y, 0.0f, 1.0f) * H, h * 0.5f,
                                    std::max(h * 0.5f, H - h * 0.5f));
        return {cx - w * 0.5f, cy - h * 0.5f, w, h};
    }

    void draw_fps_text(const menu_font::Font &f, SDL_Texture *tex, float em, const char *text, float x,
                       float baseline, Color c) const {
        static constexpr float O[][2] = {{-1.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, -1.0f}, {0.0f, 1.0f},
                                         {-0.75f, -0.75f}, {0.75f, -0.75f}, {-0.75f, 0.75f}, {0.75f, 0.75f}};
        const Color outline{30, 20, 12, 235};
        for (const auto &o : O) draw_text(f, tex, em, text, x + o[0], baseline + o[1], outline);
        draw_text(f, tex, em, text, x, baseline, c);
    }

    // Floating FPS counter: starts in the middle of the screen and can be dragged anywhere.
    void draw_fps_overlay(float W, float H) {
        ensure_fonts();
        if (!tex_.button_font) return;
        const FpsBox b = fps_box(W, H);
        const Uint64 now = SDL_GetTicks();
        const float cw = 2.0f + 8.0f * std::abs(std::cos(float(now) * 0.0045f));
        draw_tex(tex_.coin, b.x + 12.0f - cw * 0.5f, b.y + 3.0f, cw, 12.0f);
        char text[32];
        if (fps_ > 0.05f) std::snprintf(text, sizeof text, "%.1f FPS", fps_);
        else std::snprintf(text, sizeof text, "Measuring");
        constexpr float em = 10.2f;
        draw_fps_text(menu_font::BUTTON_FONT, tex_.button_font, em, text, b.x + 19.0f,
                      b.y + b.h * 0.5f + text_cap(menu_font::BUTTON_FONT, em) * 0.5f, {255, 226, 64, 255});
    }

    static const char *row_label(int row) {
        switch (row) {
        case ROW_RESOLUTION: return "Resolution";
        case ROW_FPS: return "FPS Limit";
        case ROW_FPS_COUNTER: return "FPS Counter";
        case ROW_FULLSCREEN: return "Fullscreen";
        case ROW_THEME: return "Theme";
        default: return "Resume";
        }
    }

    std::string row_value(int row) const {
        switch (row) {
        case ROW_RESOLUTION: {
            const char *label = scale_label(settings_.resolution);
            return label ? label : std::to_string(settings_.resolution) + "x";
        }
        case ROW_FPS: {
            if (settings_.vsync) return "Sync";
            if (settings_.fps_limit == 0) return "Uncapped";
            const int index = fps_preset_index(settings_);
            if (FPS_PRESETS[index].limit == settings_.fps_limit) return FPS_PRESETS[index].label;
            return std::to_string(settings_.fps_limit);
        }
        case ROW_FPS_COUNTER: return settings_.show_fps ? "On" : "Off";
        case ROW_FULLSCREEN: return settings_.fullscreen ? "On" : "Off";
        case ROW_THEME: return level_theme_label(settings_.theme);
        default: return "";
        }
    }

    void toggle(bool in_level_state) {
        if (open_) {
            close();
            return;
        }
        const bool reopening = closing_;
        open_ = true;
        closing_ = false;
        in_level_ = in_level_state;
        last_tick_ = SDL_GetTicks();
        if (!reopening) {
            selected_ = 0;
            bracket_pos_ = 0.0f;
            sel_pulse_ = 0.0f;
            value_pulse_ = 0.0f;
            value_pulse_row_ = 0;
        } else if (reopening && anim_ <= 0.0f) {
            anim_ = 0.0f;
        }
        pad_dir_ = 0;
        pad_repeat_ = 0;
        dragging_fps_ = false;
        if (in_level_ && pause_) pause_(true);
        LOG("menu: opened (%s)", in_level_ ? "in-level pause" : "overlay");
    }

    void move(int delta) {
        const int next = (selected_ + delta + ROW_COUNT) % ROW_COUNT;
        if (next == selected_) return;
        selected_ = next;
        sel_pulse_ = 1.0f;
    }

    void pulse_value(int row) {
        value_pulse_row_ = row;
        value_pulse_ = 1.0f;
    }

    void apply_pad_dir(int code) {
        if (code <= 2) move(code == 1 ? -1 : 1);
        else adjust(code == 3 ? -1 : 1);
    }

    void activate() {
        switch (selected_) {
        case ROW_RESOLUTION:
        case ROW_FPS:
        case ROW_THEME: adjust(1); break;
        case ROW_FPS_COUNTER: set_fps_counter(!settings_.show_fps); break;
        case ROW_FULLSCREEN: set_fullscreen(!settings_.fullscreen); break;
        case ROW_RESUME: close(); break;
        default: break;
        }
    }

    void adjust(int delta) {
        switch (selected_) {
        case ROW_RESOLUTION: {
            // Find the preset closest to the current scale, so a hand-edited
            // value steps to its neighbour instead of jumping back to 1x.
            int index = 0, best_diff = 1 << 30;
            for (int i = 0; i < SCALE_PRESET_COUNT; ++i) {
                const int diff = std::abs(SCALE_PRESETS[i].scale - settings_.resolution);
                if (diff < best_diff) index = i, best_diff = diff;
            }
            index = std::clamp(index + delta, 0, SCALE_PRESET_COUNT - 1);
            set_resolution(SCALE_PRESETS[index].scale);
            break;
        }
        case ROW_FPS: {
            const int index = std::clamp(fps_preset_index(settings_) + delta, 0, FPS_PRESET_COUNT - 1);
            set_fps_preset(index);
            break;
        }
        case ROW_FPS_COUNTER: set_fps_counter(delta > 0); break;
        case ROW_FULLSCREEN: set_fullscreen(delta > 0); break;
        case ROW_THEME: {
            const int next = ((settings_.theme + delta) % LEVEL_THEME_COUNT + LEVEL_THEME_COUNT) % LEVEL_THEME_COUNT;
            set_theme(next);
            break;
        }
        default: break;
        }
    }

    void set_resolution(int scale) {
        scale = std::clamp(scale, 1, MAX_RESOLUTION_SCALE);
        if (settings_.resolution == scale) return;
        settings_.resolution = scale;
        pica::set_resolution_scale(scale);
        settings_.save();
        pulse_value(ROW_RESOLUTION);
        LOG("graphics: resolution set to %dx", scale);
    }

    void set_fps_preset(int index) {
        const FpsPreset &preset = FPS_PRESETS[index];
        if (settings_.vsync == preset.vsync && settings_.fps_limit == preset.limit) return;
        settings_.vsync = preset.vsync;
        settings_.fps_limit = preset.limit;
        SDL_SetRenderVSync(renderer_, preset.vsync ? 1 : 0);
        settings_.save();
        pulse_value(ROW_FPS);
        LOG("graphics: fps limit %s, vsync %s", preset.label, preset.vsync ? "on" : "off");
    }

    void set_fps_counter(bool on) {
        if (settings_.show_fps == on) return;
        settings_.show_fps = on;
        settings_.save();
        pulse_value(ROW_FPS_COUNTER);
        LOG("menu: fps counter %s", on ? "on" : "off");
    }

    void set_fullscreen(bool on) {
        if (settings_.fullscreen == on) return;
        SDL_SetWindowFullscreen(window_, on);
        settings_.fullscreen = (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0;
        settings_.save();
        pulse_value(ROW_FULLSCREEN);
    }

    void set_theme(int theme) {
        theme = level_theme_clamp(theme);
        if (settings_.theme == theme) return;
        settings_.theme = theme;
        settings_.save();
        pulse_value(ROW_THEME);
        LOG("menu: level theme %s", level_theme_label(theme));
    }

    SDL_Window *window_ = nullptr;
    SDL_Renderer *renderer_ = nullptr;
    Settings &settings_;
    std::function<void(bool)> pause_;
    bool open_ = false;
    bool closing_ = false;
    bool in_level_ = false;
    int selected_ = 0;
    int pad_dir_ = 0;       // 1 up, 2 down, 3 left, 4 right; 0 none
    Uint64 pad_repeat_ = 0;
    float fps_ = 0.0f;
    float anim_ = 0.0f;         // 0 hidden, 1 fully open
    float bracket_pos_ = 0.0f;  // gliding row position of the selection
    float sel_pulse_ = 0.0f;    // bracket pop after moving the selection
    float value_pulse_ = 0.0f;  // value chip bounce after changing a setting
    int value_pulse_row_ = 0;
    Uint64 last_tick_ = 0;
    bool dragging_fps_ = false;
    float drag_dx_ = 0.0f, drag_dy_ = 0.0f;
    MenuTextures tex_;
};

} // namespace frontend
