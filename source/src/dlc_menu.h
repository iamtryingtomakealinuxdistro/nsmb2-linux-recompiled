#pragma once

// World button on the World Map and DLC button on the main menu for NSMB2.
//
// NSMB2 is single-screen, so the 3DS bottom LCD (its native touch world
// select) is hidden. In the World Map scene (scene 18) this overlay draws a
// white Nintendo-style "World" button with gold brackets and a globe on the
// first screen. It opens a gold-framed world-select panel with the nine
// honeycomb world medallions (W1-W6, W?, W?, W*), coloured for unlocked
// worlds and silver-grey for locked ones. Choosing an unlocked world sends
// the same bottom-screen touch the game expects from its own world select,
// so the game makes the switch itself. The World button is not on the title
// screen.
//
// The main menu (scene 5, menu state 4 at 0x005F49C0) keeps the native Solo
// Play row and Options bar. A large shiny gold "DLC" button covers the native
// Co-op Play row; clicking it (or pressing D / controller Y) asks the player
// to insert NSMB2 DLC. The prompt closes with OK, Enter/Space, Escape or B.
// Up/Down move the main-menu focus between Solo Play and DLC; A or Enter
// opens the DLC prompt while DLC is focused.
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "log.h"
#include "memory.h"
#include "menu_font_data.h"

namespace frontend {

class DlcMenu {
public:
    explicit DlcMenu(SDL_Renderer *renderer) : renderer_(renderer) {}
    ~DlcMenu() { release(); }
    DlcMenu(const DlcMenu &) = delete;
    DlcMenu &operator=(const DlcMenu &) = delete;

    // True while the DLC prompt is open.
    bool dialog_open() const { return dialog_open_; }
    // True while our overlay wants input events before the emulator menu:
    // the DLC prompt, the world select, or an ongoing world switch.
    bool modal_open() const { return dialog_open_ || world_panel_open_ || world_travel_; }
    // True while game input must stay hidden from the game.
    bool blocks_input() const {
        return dialog_open_ || world_panel_open_ || world_travel_ || swallow_pointer_;
    }

    // A or Start follows the player's current control binding; Enter/Space/D
    // are always available for the DLC prompt.
    void set_confirm_binding(int key_scancode, int pad_button) {
        confirm_key_ = key_scancode;
        confirm_pad_ = pad_button;
    }

    // Main menu input policy: directional input never reaches the native menu,
    // so the native cursor stays on Solo Play and cannot move to the hidden
    // Co-op row. DLC is reached with Up/Down, a click, or its keys.
    void filter_game_input(uint32_t &buttons, int16_t &circle_x, int16_t &circle_y) const {
        if (!main_menu_active()) return;
        // HID bits for right, left, up and down (0x10..0x80).
        constexpr uint32_t kDirections = (1u << 4) | (1u << 5) | (1u << 6) | (1u << 7);
        buttons &= ~kDirections;
        circle_x = 0;
        circle_y = 0;
    }

    // True when a pointer press at this point must not become a native touch.
    // On the main menu the hidden Co-op Play row sits under the DLC button, so
    // a drag from Solo Play or from outside the game must not press Co-op Play.
    // On the world map the World button and our modal panel handle their own
    // clicks, so those must not reach the game's hidden touch screen either.
    bool blocks_touch(float lx, float ly, float W, float H) const {
        if (main_menu_active()) {
            if (dialog_open_ || swallow_pointer_) return true;
            return point_in(button_box(W, H), lx, ly);
        }
        if (world_map_active()) {
            if (world_panel_open_ || world_travel_ || swallow_pointer_) return true;
            return point_in(world_button_box(W, H), lx, ly);
        }
        return false;
    }

    static uint16_t current_scene() {
        if (!mem::is_committed(0x005EE930)) return 0xFFFF;
        return uint16_t(mem::read32(0x005EE930) >> 16);
    }

    static uint32_t current_menu_state() {
        if (!mem::is_committed(0x005F49C0)) return 0;
        return mem::read32(0x005F49C0);
    }

    // Main menu detection (pinned European NSMB2): scene 5, menu state 4.
    // File select uses menu state 9, so the overlay never covers save files.
    static bool main_menu_active() { return current_scene() == 5 && current_menu_state() == 4; }

    // World Map detection (pinned European NSMB2): scene 18.
    static bool world_map_active() { return current_scene() == 18; }

    // Feeds the game's own world-select screen after the player chooses a
    // world in our first-screen panel: hold a native bottom-screen touch on
    // that world's icon, then keep the game input quiet while the map changes.
    void apply_world_input(uint32_t &buttons, bool &touching, uint16_t &touch_x, uint16_t &touch_y) {
        (void)buttons;
        if (!world_travel_) return;
        if (current_scene() != 18) {
            // The game already left the world map: stop suppressing input.
            world_travel_ = false;
            LOG("worldmap: world switch interrupted");
            return;
        }
        const Uint64 now = SDL_GetTicks();
        const Uint64 elapsed = now >= world_travel_start_ ? now - world_travel_start_ : 0;
        constexpr Uint64 kSettleMs = 80;  // let the panel close first
        constexpr Uint64 kHoldMs = 280;   // hold the touch on the world icon
        constexpr Uint64 kWaitMs = 1800;  // the game plays its world-switch transition
        if (elapsed >= kSettleMs && elapsed < kSettleMs + kHoldMs) {
            const int world = std::clamp(world_travel_world_, 0, WORLD_COUNT - 1);
            touching = true;
            touch_x = uint16_t(WORLD_TAP_X[world]);
            touch_y = uint16_t(WORLD_TAP_Y[world]);
        }
        if (elapsed >= kSettleMs + kHoldMs + kWaitMs) {
            world_travel_ = false;
            LOG("worldmap: world switch finished");
        }
    }

    // Returns true when this overlay used the event and it must not reach the game.
    bool handle_event(const SDL_Event &e, int logical_w, int logical_h, bool game_menu_visible) {
        const bool main = main_menu_active();
        const bool wm = world_map_active();
        if (!main) {
            dialog_open_ = false;
            focus_ = FOCUS_SOLO;
            stick_y_ = 0;
        }
        if (!wm) world_panel_open_ = false;
        if (!main && !wm) {
            if (!world_travel_) swallow_pointer_ = false;
            return false;
        }

        // Swallow leftover mouse presses and clicks from closing our overlay,
        // so a click cannot leak into the hidden native touch screen.
        if (swallow_pointer_ && !dialog_open_ && !world_panel_open_) {
            float gx = 0.0f, gy = 0.0f;
            const bool mouse_down = (SDL_GetMouseState(&gx, &gy) & SDL_BUTTON_LMASK) != 0;
            if (!mouse_down) {
                swallow_pointer_ = false;
                if (e.type == SDL_EVENT_MOUSE_BUTTON_UP) return true;
            } else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_MOTION) {
                return true;
            }
        }

        // A world switch is under way: keep stray input from changing anything.
        if (world_travel_) {
            switch (e.type) {
            case SDL_EVENT_KEY_DOWN:
            case SDL_EVENT_KEY_UP:
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            case SDL_EVENT_GAMEPAD_BUTTON_UP:
            case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP:
            case SDL_EVENT_MOUSE_MOTION:
                return true;
            default:
                return false;
            }
        }

        const float W = float(logical_w), H = float(logical_h);

        if (main) {
            if (dialog_open_) {
                switch (e.type) {
                case SDL_EVENT_KEY_DOWN:
                    if (!e.key.repeat) {
                        const SDL_Keycode key = e.key.key;
                        const SDL_Scancode sc = e.key.scancode;
                        if (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE || key == SDLK_ESCAPE ||
                            key == SDLK_BACKSPACE || key == SDLK_D || int(sc) == confirm_key_ ||
                            sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER || sc == SDL_SCANCODE_SPACE ||
                            sc == SDL_SCANCODE_ESCAPE || sc == SDL_SCANCODE_BACKSPACE || sc == SDL_SCANCODE_D)
                            close_dialog();
                    }
                    return true;
                case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                    if (e.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH || e.gbutton.button == SDL_GAMEPAD_BUTTON_EAST ||
                        e.gbutton.button == SDL_GAMEPAD_BUTTON_START || int(e.gbutton.button) == confirm_pad_)
                        close_dialog();
                    return true;
                case SDL_EVENT_MOUSE_BUTTON_DOWN:
                    if (e.button.button == SDL_BUTTON_LEFT) {
                        float lx = 0.0f, ly = 0.0f;
                        if (to_logical(e.button.x, e.button.y, lx, ly) && point_in(ok_box(W, H), lx, ly))
                            close_dialog(true);
                    }
                    return true;
                case SDL_EVENT_MOUSE_BUTTON_UP:
                case SDL_EVENT_MOUSE_MOTION:
                    return true;
                default:
                    return false;
                }
            }
            if (game_menu_visible) return false;
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
                const SDL_Scancode sc = e.key.scancode;
                if (sc == SDL_SCANCODE_DOWN || sc == SDL_SCANCODE_S) {
                    focus_ = (focus_ + 1) % FOCUS_COUNT;
                    return true;
                }
                if (sc == SDL_SCANCODE_UP || sc == SDL_SCANCODE_W) {
                    focus_ = (focus_ + FOCUS_COUNT - 1) % FOCUS_COUNT;
                    return true;
                }
                const bool confirm = sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER ||
                                     sc == SDL_SCANCODE_SPACE || sc == SDL_SCANCODE_D || int(sc) == confirm_key_;
                if (sc == SDL_SCANCODE_D || (confirm && focus_ == FOCUS_DLC)) {
                    open_dialog();
                    return true;
                }
            }
            if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                const int b = int(e.gbutton.button);
                if (b == SDL_GAMEPAD_BUTTON_DPAD_DOWN) {
                    focus_ = (focus_ + 1) % FOCUS_COUNT;
                    return true;
                }
                if (b == SDL_GAMEPAD_BUTTON_DPAD_UP) {
                    focus_ = (focus_ + FOCUS_COUNT - 1) % FOCUS_COUNT;
                    return true;
                }
                if (b == SDL_GAMEPAD_BUTTON_NORTH) {
                    open_dialog();
                    return true;
                }
                if (b == confirm_pad_ && focus_ == FOCUS_DLC) {
                    open_dialog();
                    return true;
                }
            }
            if (e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) {
                int dir = 0;
                if (e.gaxis.value > 16000) dir = 1;
                else if (e.gaxis.value < -16000) dir = -1;
                if (dir != stick_y_) {
                    stick_y_ = dir;
                    if (dir > 0) focus_ = (focus_ + 1) % FOCUS_COUNT;
                    else if (dir < 0) focus_ = (focus_ + FOCUS_COUNT - 1) % FOCUS_COUNT;
                }
                return true;
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) {
                float lx = 0.0f, ly = 0.0f;
                if (to_logical(e.button.x, e.button.y, lx, ly)) {
                    if (point_in(button_box(W, H), lx, ly)) {
                        focus_ = FOCUS_DLC;
                        open_dialog();
                        return true;
                    }
                    focus_ = FOCUS_SOLO;
                    stick_y_ = 0;
                }
            }
            return false;
        }

        // World Map (scene 18): first-screen world select.
        if (world_panel_open_) {
            switch (e.type) {
            case SDL_EVENT_KEY_DOWN:
                if (!e.key.repeat) {
                    const SDL_Keycode key = e.key.key;
                    const SDL_Scancode sc = e.key.scancode;
                    if (sc == SDL_SCANCODE_LEFT || key == SDLK_LEFT || key == SDLK_A) move_world_focus(-1, 0);
                    else if (sc == SDL_SCANCODE_RIGHT || key == SDLK_RIGHT || key == SDLK_D) move_world_focus(1, 0);
                    else if (sc == SDL_SCANCODE_UP || key == SDLK_UP || key == SDLK_W) move_world_focus(0, -1);
                    else if (sc == SDL_SCANCODE_DOWN || key == SDLK_DOWN || key == SDLK_S) move_world_focus(0, 1);
                    else if (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE || int(sc) == confirm_key_ ||
                             sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER || sc == SDL_SCANCODE_SPACE)
                        activate_world_focus();
                    else if (key == SDLK_ESCAPE || key == SDLK_BACKSPACE || key == SDLK_J || sc == SDL_SCANCODE_ESCAPE ||
                             sc == SDL_SCANCODE_BACKSPACE || sc == SDL_SCANCODE_J)
                        close_world_panel();
                }
                return true;
            case SDL_EVENT_KEY_UP:
                return true;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
                const int b = int(e.gbutton.button);
                if (b == SDL_GAMEPAD_BUTTON_DPAD_LEFT) move_world_focus(-1, 0);
                else if (b == SDL_GAMEPAD_BUTTON_DPAD_RIGHT) move_world_focus(1, 0);
                else if (b == SDL_GAMEPAD_BUTTON_DPAD_UP) move_world_focus(0, -1);
                else if (b == SDL_GAMEPAD_BUTTON_DPAD_DOWN) move_world_focus(0, 1);
                else if (b == SDL_GAMEPAD_BUTTON_SOUTH || b == confirm_pad_) activate_world_focus();
                else if (b == SDL_GAMEPAD_BUTTON_EAST) close_world_panel();
                return true;
            }
            case SDL_EVENT_GAMEPAD_BUTTON_UP:
            case SDL_EVENT_GAMEPAD_AXIS_MOTION:
                return true;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                if (e.button.button == SDL_BUTTON_LEFT) {
                    float lx = 0.0f, ly = 0.0f;
                    if (to_logical(e.button.x, e.button.y, lx, ly)) {
                        const int hit = world_icon_at(lx, ly, W, H);
                        if (hit >= 0) {
                            if (world_unlocked(hit)) start_world_travel(hit);
                        } else if (!point_in(world_panel_box(W, H), lx, ly)) {
                            close_world_panel(true);
                        }
                    }
                }
                return true;
            case SDL_EVENT_MOUSE_BUTTON_UP:
            case SDL_EVENT_MOUSE_MOTION:
                return true;
            default:
                return false;
            }
        }
        if (game_menu_visible) return false;
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.scancode == SDL_SCANCODE_W) {
            open_world_panel();
            return true;
        }
        if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) {
            float lx = 0.0f, ly = 0.0f;
            if (to_logical(e.button.x, e.button.y, lx, ly) && point_in(world_button_box(W, H), lx, ly)) {
                open_world_panel();
                return true;
            }
        }
        return false;
    }

    void render(SDL_Renderer *renderer, int logical_w, int logical_h) {
        if (!renderer || logical_w <= 0 || logical_h <= 0) return;
        const bool main = main_menu_active();
        const bool wm = world_map_active();
        if (!main) {
            dialog_open_ = false;
            focus_ = FOCUS_SOLO;
            stick_y_ = 0;
        }
        if (!wm) world_panel_open_ = false;
        if (!main && !wm) {
            if (!world_travel_) swallow_pointer_ = false;
            return;
        }
        ensure_textures(renderer, float(logical_w), float(logical_h));
        if (tex_renderer_ != renderer) return;
        const float W = float(logical_w), H = float(logical_h);
        const Uint64 now = SDL_GetTicks();
        const float t = float(now) * 0.001f;
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);

        if (main) {
            float mx = 0.0f, my = 0.0f;
            const bool has_mouse = mouse_logical(mx, my);
            const Box b = button_box(W, H);
            const Box panel = dialog_box(W, H);
            const Box okb = ok_box(W, H);
            const bool dlc_hot = has_mouse && point_in(b, mx, my);
            if (!dialog_open_) {
                draw_button(renderer, b, t, dlc_hot || focus_ == FOCUS_DLC);
                return;
            }

            // Dialog entrance animation: shade fades in and the panel slides up a little.
            const float age = float(now - dialog_started_) / 1000.0f;
            const float at = std::clamp(age / 0.17f, 0.0f, 1.0f);
            const float ease = 1.0f - (1.0f - at) * (1.0f - at) * (1.0f - at);
            const float dy = (1.0f - ease) * 10.0f;
            const float fade = at;
            const float ds = panel.h / 138.0f;

            SDL_SetRenderDrawColor(renderer, 6, 10, 20, Uint8(std::lround(142.0f * fade)));
            SDL_FRect shade{0.0f, 0.0f, W, H};
            SDL_RenderFillRect(renderer, &shade);

            draw_tex(renderer, tex_.panel_shadow, panel.x - 9.0f, panel.y - 8.0f + dy, panel.w + 18.0f,
                     panel.h + 18.0f, Uint8(std::lround(175.0f * fade)));
            draw_tex(renderer, tex_.panel, panel.x, panel.y + dy, panel.w, panel.h, Uint8(std::lround(255.0f * fade)));

            const float cx = panel.x + panel.w * 0.5f;
            const Rgba ink{76, 40, 4, Uint8(std::lround(255.0f * fade))};
            const Rgba ink_soft{104, 62, 18, Uint8(std::lround(255.0f * fade))};
            draw_text_centered(renderer, menu_font::BUTTON_FONT, tex_.button_font, 13.2f * ds, "Insert NSMB2 DLC",
                               cx, panel.y + dy + 34.0f * ds, ink, fade);
            // Thin gold divider line.
            SDL_SetRenderDrawColor(renderer, 156, 105, 26, Uint8(std::lround(150.0f * fade)));
            SDL_FRect rule{panel.x + 34.0f * ds, panel.y + dy + 44.0f * ds, panel.w - 68.0f * ds, 1.0f};
            SDL_RenderFillRect(renderer, &rule);
            draw_text_centered(renderer, menu_font::BUTTON_FONT, tex_.button_font, 12.0f * ds, "No DLC found.",
                               cx, panel.y + dy + 66.0f * ds, ink_soft, fade);
            draw_text_centered(renderer, menu_font::SMALL_FONT, tex_.small_font, 10.2f * ds,
                               "Insert NSMB2 DLC to play it.", cx, panel.y + dy + 82.0f * ds, ink_soft, fade);

            const Box ok = {okb.x, okb.y + dy, okb.w, okb.h};
            const bool ok_hot = has_mouse && point_in(ok, mx, my);
            draw_tex(renderer, tex_.ok_glow, ok.x - 4.0f, ok.y - 4.0f, ok.w + 8.0f, ok.h + 8.0f,
                     Uint8(std::lround((ok_hot ? 200.0f : 105.0f) * fade)));
            draw_tex(renderer, tex_.ok_button, ok.x, ok.y, ok.w, ok.h, Uint8(std::lround(255.0f * fade)));
            draw_button_label(renderer, "OK", ok, 12.4f * ds, fade);
            return;
        }

        // World Map (scene 18): the World button and its world-select panel live
        // on the first screen, which is the only screen in single-screen mode.
        if (world_panel_open_) {
            render_world_panel(renderer, W, H, now);
            return;
        }
        float mx = 0.0f, my = 0.0f;
        const bool has_mouse = mouse_logical(mx, my);
        const Box wb = world_button_box(W, H);
        const bool hot = has_mouse && point_in(wb, mx, my) && !world_travel_;
        draw_world_map_button(renderer, wb, t, hot);
    }

private:
    struct Box {
        float x, y, w, h;
    };
    struct Rgba {
        Uint8 r, g, b, a;
    };
    struct Tex {
        SDL_Texture *button = nullptr;
        SDL_Texture *button_shadow = nullptr;
        SDL_Texture *button_glow = nullptr;
        SDL_Texture *shine = nullptr;
        SDL_Texture *sparkle = nullptr;
        SDL_Texture *panel = nullptr;
        SDL_Texture *panel_shadow = nullptr;
        SDL_Texture *ok_button = nullptr;
        SDL_Texture *ok_glow = nullptr;
        SDL_Texture *wm_button = nullptr;
        SDL_Texture *wm_shadow = nullptr;
        SDL_Texture *wm_glow = nullptr;
        SDL_Texture *wm_bracket = nullptr;
        SDL_Texture *wm_globe = nullptr;
        SDL_Texture *wpanel = nullptr;
        SDL_Texture *wpanel_shadow = nullptr;
        SDL_Texture *wlink = nullptr;
        SDL_Texture *wshadow = nullptr;
        SDL_Texture *wring = nullptr;
        SDL_Texture *star_badge = nullptr;
        SDL_Texture *world_icon[9] = {};
        SDL_Texture *world_icon_locked[9] = {};
        SDL_Texture *button_font = nullptr;
        SDL_Texture *small_font = nullptr;
    };

    enum Focus : int { FOCUS_SOLO = 0, FOCUS_DLC = 1, FOCUS_COUNT = 2 };

    static constexpr float TEX_SCALE = 4.0f;

    // World select: nine worlds in the same honeycomb as the game's own bottom
    // screen (W1..W6, World Mushroom, World Flower, World Star).
    static constexpr int WORLD_COUNT = 9;
    // 4-byte world-unlock bitmask of the running world map (bit 0 = World 1).
    // In this runtime the game keeps its world map state in the 0x1676xxxx heap.
    static constexpr uint32_t WORLD_UNLOCK_MASK_ADDR = 0x16762030;
    // Medallion centres on the 400x240 first-screen canvas while the panel is open.
    static constexpr float WORLD_ICON_LX[WORLD_COUNT] = {75.0f, 125.0f, 175.0f, 225.0f, 275.0f, 325.0f,
                                                          125.0f, 225.0f, 325.0f};
    static constexpr float WORLD_ICON_LY[WORLD_COUNT] = {127.0f, 86.0f, 127.0f, 86.0f, 127.0f, 86.0f,
                                                          168.0f, 168.0f, 168.0f};
    // Native 3DS bottom-screen (320x240) touch points of the game's world select icons.
    static constexpr int WORLD_TAP_X[WORLD_COUNT] = {39, 87, 134, 182, 231, 279, 87, 183, 280};
    static constexpr int WORLD_TAP_Y[WORLD_COUNT] = {148, 109, 149, 112, 151, 113, 187, 187, 186};
    // Honeycomb links between world medallions.
    static constexpr int WORLD_LINKS[10][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 5},
                                               {0, 6}, {6, 2}, {2, 7}, {7, 3}, {5, 8}};

    SDL_Renderer *renderer_ = nullptr;
    SDL_Renderer *tex_renderer_ = nullptr;
    float tex_w_ = 0.0f, tex_h_ = 0.0f;
    Tex tex_;
    bool dialog_open_ = false;
    bool swallow_pointer_ = false;
    int focus_ = FOCUS_SOLO;
    int stick_y_ = 0;
    bool world_panel_open_ = false;
    bool world_travel_ = false;
    int world_focus_ = 0;
    int world_last_ = 0;
    int world_travel_world_ = 0;
    Uint64 world_panel_started_ = 0;
    Uint64 world_travel_start_ = 0;
    int confirm_key_ = SDL_SCANCODE_K;
    int confirm_pad_ = SDL_GAMEPAD_BUTTON_SOUTH;
    Uint64 dialog_started_ = 0;

    // All overlay geometry uses the 400x240 first-screen canvas. The main-menu
    // DLC button covers the native Co-op Play row (about 48..351 x 117..169).
    Box button_box(float W, float H) const {
        return {W * (56.0f / 400.0f), H * (100.0f / 240.0f), W * (288.0f / 400.0f), H * (70.0f / 240.0f)};
    }

    // Compact white pill in the bottom-right corner of the World Map, clear of
    // the native HUD (world name top-left, lives top-right, coins bottom-left).
    Box world_button_box(float W, float H) const {
        return {W * (276.0f / 400.0f), H * (203.0f / 240.0f), W * (116.0f / 400.0f), H * (29.0f / 240.0f)};
    }

    Box world_panel_box(float W, float H) const {
        return {W * (24.0f / 400.0f), H * (10.0f / 240.0f), W * (352.0f / 400.0f), H * (220.0f / 240.0f)};
    }

    Box dialog_box(float W, float H) const {
        const float w = std::min(W - 48.0f, W * (300.0f / 400.0f));
        const float h = std::min(H - 28.0f, H * (138.0f / 240.0f));
        return {(W - w) * 0.5f, (H - h) * 0.5f - 2.0f * (H / 240.0f), w, h};
    }

    Box ok_box(float W, float H) const {
        const Box p = dialog_box(W, H);
        const float scale = p.w / 300.0f;
        const float w = 86.0f * scale, h = 26.0f * scale;
        return {p.x + (p.w - w) * 0.5f, p.y + p.h - 39.0f * scale, w, h};
    }

    static float world_radius(float W, float H) { return 25.0f * std::min(W / 400.0f, H / 240.0f); }

    static void world_icon_center(int world, float W, float H, float &cx, float &cy) {
        cx = W * (WORLD_ICON_LX[world] / 400.0f);
        cy = H * (WORLD_ICON_LY[world] / 240.0f);
    }

    // Current world of the active save record while the world map is running
    // (0 = World 1 .. 8 = World Star). Returns -1 if the record is not readable.
    static int current_world() {
        constexpr uint32_t SAVE_WORLD_ADDR = 0x16773299;
        if (!mem::is_committed(SAVE_WORLD_ADDR)) return -1;
        return int(mem::ptr(SAVE_WORLD_ADDR)[0]);
    }

    static bool world_unlocked(int world) {
        if (world < 0 || world >= WORLD_COUNT) return false;
        uint32_t mask = 1u;
        if (mem::is_committed(WORLD_UNLOCK_MASK_ADDR)) {
            const uint32_t raw = mem::read32(WORLD_UNLOCK_MASK_ADDR);
            if ((raw & 0x1FFu) != 0u) mask = raw;
        }
        mask |= 1u; // World 1 is always open.
        return ((mask >> world) & 1u) != 0u;
    }

    int world_icon_at(float lx, float ly, float W, float H) const {
        const float r = world_radius(W, H);
        for (int i = 0; i < WORLD_COUNT; ++i) {
            float cx = 0.0f, cy = 0.0f;
            world_icon_center(i, W, H, cx, cy);
            const float dx = lx - cx, dy = ly - cy;
            if (dx * dx + dy * dy <= r * r) return i;
        }
        return -1;
    }

    void move_world_focus(int dx, int dy) {
        const int f = std::clamp(world_focus_, 0, WORLD_COUNT - 1);
        int best = -1;
        float best_score = 1e9f;
        for (int i = 0; i < WORLD_COUNT; ++i) {
            if (i == f || !world_unlocked(i)) continue;
            const float ddx = WORLD_ICON_LX[i] - WORLD_ICON_LX[f];
            const float ddy = WORLD_ICON_LY[i] - WORLD_ICON_LY[f];
            float along = 0.0f, across = 0.0f;
            if (dx > 0) {
                if (ddx <= 8.0f) continue;
                along = ddx;
                across = std::fabs(ddy);
            } else if (dx < 0) {
                if (ddx >= -8.0f) continue;
                along = -ddx;
                across = std::fabs(ddy);
            } else if (dy > 0) {
                if (ddy <= 8.0f) continue;
                along = ddy;
                across = std::fabs(ddx);
            } else if (dy < 0) {
                if (ddy >= -8.0f) continue;
                along = -ddy;
                across = std::fabs(ddx);
            } else {
                continue;
            }
            const float score = along + across * 1.65f;
            if (score < best_score) {
                best_score = score;
                best = i;
            }
        }
        if (best >= 0) world_focus_ = best;
    }

    void activate_world_focus() {
        if (world_focus_ >= 0 && world_focus_ < WORLD_COUNT && world_unlocked(world_focus_))
            start_world_travel(world_focus_);
    }

    void open_world_panel() {
        if (!world_map_active() || world_travel_ || world_panel_open_) return;
        world_panel_open_ = true;
        world_panel_started_ = SDL_GetTicks();
        int focus = current_world();
        if (focus < 0 || focus >= WORLD_COUNT || !world_unlocked(focus)) focus = world_last_;
        world_focus_ = focus;
        world_last_ = focus;
        if (!world_unlocked(world_focus_)) {
            for (int i = 0; i < WORLD_COUNT; ++i) {
                if (world_unlocked(i)) {
                    world_focus_ = i;
                    break;
                }
            }
        }
        swallow_pointer_ = false;
        LOG("worldmap: World button opened world select");
    }

    void close_world_panel(bool pointer_may_be_down = false) {
        world_panel_open_ = false;
        float gx = 0.0f, gy = 0.0f;
        const bool mouse_down = (SDL_GetMouseState(&gx, &gy) & SDL_BUTTON_LMASK) != 0;
        swallow_pointer_ = pointer_may_be_down || mouse_down;
        LOG("worldmap: world select closed");
    }

    void start_world_travel(int world) {
        world_panel_open_ = false;
        world_focus_ = world;
        world_last_ = world;
        world_travel_world_ = world;
        world_travel_ = true;
        world_travel_start_ = SDL_GetTicks();
        swallow_pointer_ = true;
        LOG("worldmap: World select -> world %d", world + 1);
    }

    static bool point_in(const Box &b, float x, float y) {
        return x >= b.x && x <= b.x + b.w && y >= b.y && y <= b.y + b.h;
    }

    bool to_logical(float wx, float wy, float &lx, float &ly) const {
        if (!renderer_) return false;
        return SDL_RenderCoordinatesFromWindow(renderer_, wx, wy, &lx, &ly);
    }

    bool mouse_logical(float &lx, float &ly) const {
        if (!renderer_) return false;
        float mx = 0.0f, my = 0.0f;
        SDL_GetMouseState(&mx, &my);
        return SDL_RenderCoordinatesFromWindow(renderer_, mx, my, &lx, &ly);
    }

    void open_dialog() {
        dialog_open_ = true;
        dialog_started_ = SDL_GetTicks();
        LOG("dlc: opened insert prompt");
    }

    void close_dialog(bool pointer_may_be_down = false) {
        dialog_open_ = false;
        float gx = 0.0f, gy = 0.0f;
        const bool mouse_down = (SDL_GetMouseState(&gx, &gy) & SDL_BUTTON_LMASK) != 0;
        swallow_pointer_ = pointer_may_be_down || mouse_down;
        LOG("dlc: closed insert prompt");
    }

    static Rgba mix(Rgba a, Rgba b, float t) {
        t = std::clamp(t, 0.0f, 1.0f);
        auto c = [t](Uint8 x, Uint8 y) { return Uint8(std::lround(float(x) + (float(y) - float(x)) * t)); };
        return {c(a.r, b.r), c(a.g, b.g), c(a.b, b.b), c(a.a, b.a)};
    }

    static float box_radius(float h) { return std::min(h * 0.33f, 13.0f); }

    static float sd_round_box(float x, float y, float w, float h, float r) {
        const float cx = w * 0.5f, cy = h * 0.5f;
        const float qx = std::abs(x - cx) - (cx - r);
        const float qy = std::abs(y - cy) - (cy - r);
        const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
        return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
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

    // Soft glow/shadow texture around a rounded box, expressed in logical pixels.
    SDL_Texture *glow_texture(float w, float h, float radius, float spread, Rgba color) const {
        const float S = TEX_SCALE;
        const int pw = std::max(1, int(std::lround(w * S))), ph = std::max(1, int(std::lround(h * S)));
        std::vector<Uint8> px(size_t(pw) * size_t(ph) * 4, 0);
        for (int j = 0; j < ph; ++j) {
            const float y = (float(j) + 0.5f) / S;
            for (int i = 0; i < pw; ++i) {
                const float x = (float(i) + 0.5f) / S;
                const float d = sd_round_box(x, y, w, h, radius);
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

    SDL_Texture *gold_button_texture(float w, float h) const {
        const float S = TEX_SCALE;
        const int pw = std::max(1, int(std::lround(w * S))), ph = std::max(1, int(std::lround(h * S)));
        std::vector<Uint8> px(size_t(pw) * size_t(ph) * 4, 0);
        const float r = box_radius(h);
        for (int j = 0; j < ph; ++j) {
            const float y = (float(j) + 0.5f) / S;
            const float t = y / h;
            for (int i = 0; i < pw; ++i) {
                const float x = (float(i) + 0.5f) / S;
                const float sd = sd_round_box(x, y, w, h, r);
                const float cov = std::clamp(0.5f - sd * S, 0.0f, 1.0f);
                if (cov <= 0.0f) continue;
                // Rich gold vertical gradient.
                Rgba c;
                if (t < 0.40f) c = mix({255, 249, 201, 255}, {255, 218, 76, 255}, t / 0.40f);
                else if (t < 0.72f) c = mix({255, 218, 76, 255}, {250, 179, 22, 255}, (t - 0.40f) / 0.32f);
                else c = mix({250, 179, 22, 255}, {200, 112, 4, 255}, (t - 0.72f) / 0.28f);
                // Warm light from the upper left.
                const float dx = (x - w * 0.27f) / (w * 0.34f);
                const float dy2 = (y - h * 0.28f) / (h * 0.34f);
                const float hi = std::exp(-(dx * dx + dy2 * dy2));
                c = mix(c, {255, 255, 230, 255}, hi * 0.34f);
                const float edge = -sd;
                // Bright inner bevel ridge and dark outer rim.
                if (edge < 2.15f) {
                    const float rim = std::clamp(1.0f - edge / 1.45f, 0.0f, 1.0f);
                    const float ridge = std::exp(-std::pow((edge - 2.05f) / 0.75f, 2.0f));
                    c = mix(c, {255, 250, 205, 255}, ridge * 0.72f);
                    c = mix(c, {96, 49, 2, 255}, rim * 0.95f);
                }
                // Glossy sky reflection across the upper half.
                if (t < 0.47f && edge > 1.9f) {
                    const float band = std::pow(1.0f - t / 0.47f, 1.35f);
                    c = mix(c, {255, 255, 248, 255}, band * 0.58f);
                }
                // Soft warm shade at the bottom.
                const float bottom_shade = std::exp(-std::pow((t - 0.92f) / 0.10f, 2.0f));
                c = mix(c, {122, 63, 0, 255}, bottom_shade * 0.26f * std::clamp((edge - 1.4f) / 2.0f, 0.0f, 1.0f));
                Uint8 *o = &px[(size_t(j) * pw + i) * 4];
                o[0] = c.r;
                o[1] = c.g;
                o[2] = c.b;
                o[3] = Uint8(std::lround(cov * 255.0f));
            }
        }
        return create_texture(pw, ph, px);
    }

    SDL_Texture *shine_texture(float w, float h) const {
        const float S = TEX_SCALE;
        const int pw = std::max(1, int(std::lround(w * S))), ph = std::max(1, int(std::lround(h * S)));
        std::vector<Uint8> px(size_t(pw) * size_t(ph) * 4, 0);
        const float sigma = 4.6f;
        for (int j = 0; j < ph; ++j) {
            const float y = (float(j) + 0.5f) / S;
            const float vf = std::pow(std::max(0.0f, std::sin(3.14159265f * y / h)), 0.55f);
            const float center = w * 0.5f + (y - h * 0.5f) * 0.52f;
            for (int i = 0; i < pw; ++i) {
                const float x = (float(i) + 0.5f) / S;
                const float a = 205.0f * vf * std::exp(-std::pow((x - center) / sigma, 2.0f));
                if (a < 1.0f) continue;
                Uint8 *o = &px[(size_t(j) * pw + i) * 4];
                o[0] = 255;
                o[1] = 253;
                o[2] = 232;
                o[3] = Uint8(std::lround(std::min(a, 255.0f)));
            }
        }
        return create_texture(pw, ph, px);
    }

    SDL_Texture *sparkle_texture(float size) const {
        const float S = TEX_SCALE;
        const int pw = std::max(1, int(std::lround(size * S)));
        std::vector<Uint8> px(size_t(pw) * size_t(pw) * 4, 0);
        for (int j = 0; j < pw; ++j) {
            const float y = ((float(j) + 0.5f) / S - size * 0.5f) / (size * 0.5f);
            for (int i = 0; i < pw; ++i) {
                const float x = ((float(i) + 0.5f) / S - size * 0.5f) / (size * 0.5f);
                const float r = std::sqrt(x * x + y * y);
                const float core = std::exp(-r * r * 42.0f);
                const float hr = std::exp(-std::abs(y) * 34.0f) * std::exp(-std::abs(x) * 2.2f);
                const float vr = std::exp(-std::abs(x) * 34.0f) * std::exp(-std::abs(y) * 2.2f);
                const float d1 = std::exp(-std::abs(x - y) * 30.0f) * std::exp(-std::abs(x + y) * 3.4f) * 0.45f;
                const float d2 = std::exp(-std::abs(x + y) * 30.0f) * std::exp(-std::abs(x - y) * 3.4f) * 0.45f;
                const float v = std::clamp(std::max(core * 1.5f, hr + vr + d1 + d2), 0.0f, 1.0f);
                if (v < 0.01f) continue;
                Uint8 *o = &px[(size_t(j) * pw + i) * 4];
                o[0] = 255;
                o[1] = 252;
                o[2] = 224;
                o[3] = Uint8(std::lround(v * 255.0f));
            }
        }
        return create_texture(pw, pw, px);
    }

    SDL_Texture *panel_texture(float w, float h) const {
        const float S = TEX_SCALE;
        const int pw = std::max(1, int(std::lround(w * S))), ph = std::max(1, int(std::lround(h * S)));
        std::vector<Uint8> px(size_t(pw) * size_t(ph) * 4, 0);
        const float R = 11.5f, frame = 5.2f;
        const float iw = w - frame * 2.0f, ih = h - frame * 2.0f;
        const float iR = std::max(4.0f, R - frame);
        const float rivets[4][2] = {{10.5f, 10.5f}, {w - 10.5f, 10.5f}, {10.5f, h - 10.5f}, {w - 10.5f, h - 10.5f}};
        for (int j = 0; j < ph; ++j) {
            const float y = (float(j) + 0.5f) / S;
            for (int i = 0; i < pw; ++i) {
                const float x = (float(i) + 0.5f) / S;
                const float sd = sd_round_box(x, y, w, h, R);
                const float cov = std::clamp(0.5f - sd * S, 0.0f, 1.0f);
                if (cov <= 0.0f) continue;
                const float isd = sd_round_box(x - frame, y - frame, iw, ih, iR);
                Rgba c;
                if (isd > 0.0f) {
                    // Gold metal frame with bevel, dark rim and corner rivets.
                    const float ft = std::clamp(y / h, 0.0f, 1.0f);
                    c = mix({255, 239, 172, 255}, {208, 137, 25, 255}, ft);
                    const float rim = std::clamp(1.0f + sd / 1.25f, 0.0f, 1.0f);
                    c = mix(c, {102, 57, 5, 255}, rim * 0.92f);
                    const float bevel = std::clamp(1.0f - isd / 1.25f, 0.0f, 1.0f);
                    c = mix(c, {255, 250, 214, 255}, bevel * 0.65f);
                    const float groove = std::clamp(1.0f + isd / 0.8f, 0.0f, 1.0f);
                    c = mix(c, {128, 76, 10, 255}, groove * 0.55f);
                    for (const auto &rv : rivets) {
                        const float rdx = x - rv[0], rdy = y - rv[1];
                        const float rr = std::sqrt(rdx * rdx + rdy * rdy);
                        if (rr >= 2.5f) continue;
                        const float rc = std::clamp((2.5f - rr) * S, 0.0f, 1.0f);
                        Rgba sc = mix({255, 247, 205, 255}, {154, 91, 11, 255},
                                      std::clamp((y - rv[1] + 2.5f) / 5.0f, 0.0f, 1.0f));
                        const float hl = std::sqrt((rdx + 0.55f) * (rdx + 0.55f) + (rdy + 0.55f) * (rdy + 0.55f));
                        if (hl < 1.0f) sc = mix(sc, {255, 255, 244, 255}, std::clamp((1.0f - hl) * 3.0f, 0.0f, 1.0f) * 0.9f);
                        c = mix(c, sc, rc);
                    }
                } else {
                    // Cream paper panel with faint diagonal gold stripes and inner shadow.
                    const float pt = std::clamp((y - frame) / ih, 0.0f, 1.0f);
                    c = mix({255, 251, 234, 255}, {255, 233, 162, 255}, pt * 0.9f);
                    const float stripe = std::fmod((x + y) / 17.0f, 1.0f);
                    if (stripe < 0.5f) c = mix(c, {255, 245, 196, 255}, 0.34f);
                    const float edge = -isd;
                    const float shadow = std::clamp(1.0f - edge / 3.2f, 0.0f, 1.0f);
                    c = mix(c, {153, 99, 22, 255}, shadow * 0.34f);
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

    // White glossy pill in the style of NSMB2's native Solo Play frame.
    SDL_Texture *white_button_texture(float w, float h) const {
        const float S = TEX_SCALE;
        const int pw = std::max(1, int(std::lround(w * S))), ph = std::max(1, int(std::lround(h * S)));
        std::vector<Uint8> px(size_t(pw) * size_t(ph) * 4, 0);
        const float r = box_radius(h);
        for (int j = 0; j < ph; ++j) {
            const float y = (float(j) + 0.5f) / S;
            const float t = y / h;
            for (int i = 0; i < pw; ++i) {
                const float x = (float(i) + 0.5f) / S;
                const float sd = sd_round_box(x, y, w, h, r);
                const float cov = std::clamp(0.5f - sd * S, 0.0f, 1.0f);
                if (cov <= 0.0f) continue;
                Rgba c;
                if (t < 0.45f) c = mix({255, 255, 252, 255}, {245, 247, 251, 255}, t / 0.45f);
                else if (t < 0.78f) c = mix({245, 247, 251, 255}, {224, 229, 238, 255}, (t - 0.45f) / 0.33f);
                else c = mix({224, 229, 238, 255}, {196, 204, 218, 255}, (t - 0.78f) / 0.22f);
                const float dx = (x - w * 0.24f) / (w * 0.32f);
                const float dy2 = (y - h * 0.25f) / (h * 0.38f);
                const float hi = std::exp(-(dx * dx + dy2 * dy2));
                c = mix(c, {255, 255, 255, 255}, hi * 0.5f);
                const float edge = -sd;
                if (edge < 2.0f) {
                    const float rim = std::clamp(1.0f - edge / 1.25f, 0.0f, 1.0f);
                    const float ridge = std::exp(-std::pow((edge - 1.95f) / 0.55f, 2.0f));
                    c = mix(c, {255, 255, 255, 255}, ridge * 0.9f);
                    c = mix(c, {58, 58, 66, 255}, rim * 0.96f);
                }
                if (t < 0.46f && edge > 1.8f) {
                    const float band = std::pow(1.0f - t / 0.46f, 1.6f);
                    c = mix(c, {255, 255, 255, 255}, band * 0.55f);
                }
                const float bottom_shade = std::exp(-std::pow((t - 0.93f) / 0.09f, 2.0f));
                c = mix(c, {118, 128, 148, 255},
                        bottom_shade * 0.22f * std::clamp((edge - 1.3f) / 2.0f, 0.0f, 1.0f));
                Uint8 *o = &px[(size_t(j) * pw + i) * 4];
                o[0] = c.r;
                o[1] = c.g;
                o[2] = c.b;
                o[3] = Uint8(std::lround(cov * 255.0f));
            }
        }
        return create_texture(pw, ph, px);
    }

    // Gold corner bracket with a dark brown rim, like the native Solo Play brackets.
    SDL_Texture *gold_bracket_texture() const {
        const float SZ = 28.0f, S = TEX_SCALE;
        const int pw = std::max(1, int(std::lround(SZ * S)));
        std::vector<Uint8> px(size_t(pw) * size_t(pw) * 4, 0);
        const float c = SZ * 0.5f, R = 10.8f, T = 2.35f;
        for (int j = 0; j < pw; ++j) {
            const float y = (float(j) + 0.5f) / S;
            const float dy = y - c;
            for (int i = 0; i < pw; ++i) {
                const float x = (float(i) + 0.5f) / S;
                const float dx = x - c;
                if (dx > 0.0f || dy > 0.0f) continue;
                const float d = std::fabs(std::sqrt(dx * dx + dy * dy) - R);
                const float a = std::clamp((T - d) * S + 0.5f, 0.0f, 1.0f);
                if (a <= 0.0f) continue;
                const float core = std::clamp((T * 0.58f - d) * S + 0.5f, 0.0f, 1.0f);
                const float ang = std::atan2(-dy, -dx) / 1.5707963f;
                const Rgba fill = mix({255, 178, 16, 255}, {255, 225, 74, 255}, std::clamp(ang * 0.8f + 0.15f, 0.0f, 1.0f));
                Rgba col = mix({126, 72, 8, 255}, fill, core);
                const float spec = std::exp(-std::pow((d - T * 0.25f) / (T * 0.18f), 2.0f));
                col = mix(col, {255, 250, 190, 255}, spec * 0.5f * core);
                Uint8 *o = &px[(size_t(j) * pw + i) * 4];
                o[0] = col.r;
                o[1] = col.g;
                o[2] = col.b;
                o[3] = Uint8(std::lround(a * 255.0f));
            }
        }
        return create_texture(pw, pw, px);
    }

    // Small glossy globe icon for the World button.
    SDL_Texture *globe_texture(float size) const {
        const float S = TEX_SCALE;
        const int pw = std::max(1, int(std::lround(size * S)));
        std::vector<Uint8> px(size_t(pw) * size_t(pw) * 4, 0);
        const float c = size * 0.5f, R = size * 0.43f, k = R / 10.0f;
        auto blob = [](float x, float y, float cx, float cy, float rx, float ry) {
            const float dx = (x - cx) / rx, dy = (y - cy) / ry;
            return dx * dx + dy * dy;
        };
        for (int j = 0; j < pw; ++j) {
            const float y = (float(j) + 0.5f) / S;
            for (int i = 0; i < pw; ++i) {
                const float x = (float(i) + 0.5f) / S;
                const float dx = x - c, dy = y - c;
                const float r = std::sqrt(dx * dx + dy * dy);
                const float outer = R + 1.35f;
                if (r > outer) continue;
                const float cov = std::clamp((outer - r) * S, 0.0f, 1.0f);
                Rgba col;
                if (r > R) {
                    col = {22, 44, 66, 255};
                } else {
                    const float t = std::clamp((y - (c - R)) / (2.0f * R), 0.0f, 1.0f);
                    col = mix({112, 224, 255, 255}, {28, 126, 224, 255}, t * 0.9f);
                    const float l1 = blob(x, y, c - 3.2f * k, c - 2.6f * k, 3.1f * k, 2.3f * k);
                    const float l2 = blob(x, y, c - 1.7f * k, c + 2.5f * k, 1.5f * k, 3.1f * k);
                    const float l3 = blob(x, y, c + 2.5f * k, c - 1.2f * k, 2.0f * k, 1.8f * k);
                    const float l4 = blob(x, y, c + 3.1f * k, c + 3.0f * k, 1.7f * k, 2.9f * k);
                    const float l5 = blob(x, y, c + 5.4f * k, c - 3.4f * k, 2.2f * k, 1.5f * k);
                    const float land = std::min(std::min(std::min(l1, l2), std::min(l3, l4)), l5);
                    if (land < 1.0f) {
                        const float inner = std::clamp((1.0f - land) / 0.24f, 0.0f, 1.0f);
                        Rgba lc = mix({62, 168, 60, 255}, {126, 230, 94, 255}, std::clamp(1.0f - land, 0.0f, 1.0f) * 0.9f);
                        lc = mix({36, 116, 52, 255}, lc, inner);
                        col = lc;
                    }
                    if (r > R - 1.05f) col = mix(col, {18, 68, 106, 255}, std::clamp((r - (R - 1.05f)) * S, 0.0f, 1.0f) * 0.55f);
                    const float hx = x - (c - R * 0.32f), hy = y - (c - R * 0.36f);
                    const float hr = std::sqrt(hx * hx + hy * hy);
                    if (hr < R * 0.62f) {
                        const float a = std::clamp(1.0f - hr / (R * 0.62f), 0.0f, 1.0f);
                        col = mix(col, {255, 255, 255, 255}, a * 0.18f);
                    }
                }
                Uint8 *o = &px[(size_t(j) * pw + i) * 4];
                o[0] = col.r;
                o[1] = col.g;
                o[2] = col.b;
                o[3] = Uint8(std::lround(cov * 255.0f));
            }
        }
        return create_texture(pw, pw, px);
    }

    // Painted backdrop for one world medallion (normalized u,v in -1..1).
    static Rgba world_art(int world, float u, float v) {
        auto ellipse = [](float x, float y, float cx, float cy, float rx, float ry) {
            const float a = (x - cx) / rx, b = (y - cy) / ry;
            return a * a + b * b;
        };
        Rgba c{120, 205, 255, 255};
        switch (world) {
        case 0: { // World 1: green hills under a bright sky.
            c = mix({104, 196, 255, 255}, {196, 238, 255, 255}, std::clamp((v + 1.0f) * 0.5f, 0.0f, 1.0f));
            if (ellipse(u, v, -0.42f, -0.46f, 0.34f, 0.18f) < 1.0f || ellipse(u, v, -0.20f, -0.40f, 0.22f, 0.20f) < 1.0f)
                c = {250, 253, 255, 255};
            if (ellipse(u, v, 0.48f, -0.50f, 0.22f, 0.13f) < 1.0f) c = {246, 251, 255, 255};
            if (ellipse(u, v, 0.45f, 0.42f, 0.82f, 0.58f) < 1.0f) c = {132, 215, 92, 255};
            if (ellipse(u, v, -0.30f, 0.78f, 0.95f, 0.68f) < 1.0f)
                c = mix({86, 196, 62, 255}, {48, 158, 44, 255}, std::clamp((v - 0.1f) * 0.9f, 0.0f, 1.0f));
            break;
        }
        case 1: { // World 2: desert pyramids.
            c = mix({255, 220, 130, 255}, {255, 166, 64, 255}, std::clamp((v + 1.0f) * 0.5f, 0.0f, 1.0f));
            if (ellipse(u, v, 0.42f, -0.44f, 0.20f, 0.20f) < 1.0f) c = {255, 245, 200, 255};
            auto pyramid = [&](float apex_u, float apex_v, float height, Rgba light, Rgba dark) {
                if (v < apex_v || v > apex_v + height) return;
                const float t = (v - apex_v) / height;
                if (std::fabs(u - apex_u) > t * 0.95f) return;
                c = (u < apex_u) ? light : dark;
            };
            pyramid(0.40f, -0.18f, 0.95f, {236, 182, 82, 255}, {188, 126, 44, 255});
            pyramid(-0.22f, -0.42f, 1.25f, {246, 196, 92, 255}, {198, 136, 50, 255});
            if (v > 0.52f + 0.10f * std::sin(u * 3.6f))
                c = mix({248, 212, 124, 255}, {226, 168, 68, 255}, std::clamp((v - 0.5f) * 0.8f, 0.0f, 1.0f));
            break;
        }
        case 2: { // World 3: tropical island.
            c = mix({104, 208, 255, 255}, {206, 244, 255, 255}, std::clamp((v + 1.0f) * 0.5f, 0.0f, 1.0f));
            if (ellipse(u, v, 0.42f, -0.42f, 0.17f, 0.17f) < 1.0f) c = {255, 246, 190, 255};
            if (v > 0.06f) c = mix({40, 170, 214, 255}, {88, 214, 236, 255}, std::clamp((v - 0.05f) * 0.9f, 0.0f, 1.0f));
            if (ellipse(u, v, 0.0f, 0.62f, 0.68f, 0.32f) < 1.0f) c = {250, 228, 152, 255};
            if (std::fabs(u + 0.12f + 0.10f * v) < 0.055f && v > -0.02f && v < 0.50f) c = {132, 82, 38, 255};
            const float fu = u + 0.16f, fv = v + 0.10f;
            if (ellipse(fu, fv, 0.0f, 0.0f, 0.32f, 0.075f) < 1.0f || ellipse(fu, fv, 0.06f, 0.02f, 0.075f, 0.30f) < 1.0f ||
                ellipse(fu, fv, 0.16f, 0.10f, 0.26f, 0.075f) < 1.0f || ellipse(fu, fv, -0.16f, 0.10f, 0.26f, 0.075f) < 1.0f)
                c = {58, 170, 66, 255};
            break;
        }
        case 3: { // World 4: snowy mountains.
            c = mix({120, 182, 250, 255}, {214, 238, 255, 255}, std::clamp((v + 1.0f) * 0.5f, 0.0f, 1.0f));
            auto peak = [&](float apex_u, float apex_v, float slope, Rgba rock, Rgba snow, float snow_h) {
                if (v < apex_v || v > 0.95f) return;
                const float half = (v - apex_v) / slope;
                if (std::fabs(u - apex_u) > half) return;
                c = (v < apex_v + snow_h) ? snow : rock;
                if (std::fabs(u - apex_u) > half - 0.06f) c = mix(c, {60, 96, 160, 255}, 0.25f);
            };
            peak(0.42f, -0.28f, 1.15f, {126, 164, 222, 255}, {238, 247, 255, 255}, 0.34f);
            peak(-0.18f, -0.62f, 1.30f, {92, 132, 200, 255}, {250, 253, 255, 255}, 0.46f);
            if (v > 0.58f) c = mix({236, 244, 255, 255}, {200, 220, 246, 255}, std::clamp((v - 0.58f) * 1.6f, 0.0f, 1.0f));
            break;
        }
        case 4: { // World 5: sky and mushroom platform.
            c = mix({62, 114, 236, 255}, {152, 210, 255, 255}, std::clamp((v + 1.0f) * 0.5f, 0.0f, 1.0f));
            if (v > 0.46f + 0.11f * std::cos(u * 5.6f)) c = {248, 251, 255, 255};
            if (std::fabs(u - 0.05f) < 0.27f && v > 0.02f && v < 0.52f) c = {255, 243, 220, 255};
            if (ellipse(u, v, 0.05f, 0.02f, 0.62f, 0.42f) < 1.0f) {
                c = mix({244, 78, 62, 255}, {206, 40, 34, 255}, std::clamp((v + 0.36f) * 0.9f, 0.0f, 1.0f));
                if (ellipse(u, v, -0.22f, -0.05f, 0.15f, 0.12f) < 1.0f || ellipse(u, v, 0.28f, -0.09f, 0.13f, 0.11f) < 1.0f ||
                    ellipse(u, v, 0.05f, -0.24f, 0.12f, 0.10f) < 1.0f)
                    c = {255, 244, 238, 255};
            }
            break;
        }
        case 5: { // World 6: volcano.
            c = mix({255, 132, 58, 255}, {132, 26, 16, 255}, std::clamp((v + 1.0f) * 0.5f, 0.0f, 1.0f));
            const float apex_v = -0.60f, slope = 1.10f;
            if (v > apex_v && v < 0.95f && std::fabs(u + 0.04f) <= (v - apex_v) / slope) {
                c = mix({92, 42, 32, 255}, {46, 22, 20, 255}, std::clamp((v - apex_v) / 1.2f, 0.0f, 1.0f));
                const float t = v - apex_v;
                if (std::fabs(u + 0.04f - 0.20f * t) < 0.055f && v > -0.44f && v < 0.40f) c = {255, 198, 44, 255};
                if (std::fabs(u + 0.04f + 0.26f * t - 0.02f) < 0.045f && v > -0.30f && v < 0.52f) c = {255, 176, 36, 255};
            }
            if (ellipse(u, v, -0.04f, -0.52f, 0.17f, 0.085f) < 1.0f) c = {255, 214, 84, 255};
            break;
        }
        case 6: { // World Mushroom (pink).
            c = mix({255, 190, 230, 255}, {238, 86, 160, 255}, std::clamp((v + 1.0f) * 0.5f, 0.0f, 1.0f));
            if (std::fabs(u) < 0.25f && v > -0.05f && v < 0.66f)
                c = mix({255, 250, 242, 255}, {238, 208, 220, 255}, std::clamp((v + 0.05f) * 0.9f, 0.0f, 1.0f));
            if (ellipse(u, v, 0.0f, 0.02f, 0.68f, 0.50f) < 1.0f && v < 0.22f) {
                c = mix({255, 244, 250, 255}, {255, 196, 226, 255}, std::clamp((v + 0.45f) * 1.2f, 0.0f, 1.0f));
                if (ellipse(u, v, -0.32f, -0.02f, 0.17f, 0.13f) < 1.0f || ellipse(u, v, 0.30f, -0.08f, 0.13f, 0.11f) < 1.0f ||
                    ellipse(u, v, 0.0f, -0.28f, 0.15f, 0.11f) < 1.0f)
                    c = {255, 134, 190, 255};
            }
            break;
        }
        case 7: { // World Flower (green).
            c = mix({154, 234, 114, 255}, {34, 148, 64, 255}, std::clamp((v + 1.0f) * 0.5f, 0.0f, 1.0f));
            if (std::fabs(u + 0.04f) < 0.06f && v > -0.10f && v < 0.85f) c = {30, 118, 48, 255};
            if (ellipse(u, v, -0.22f, 0.40f, 0.24f, 0.10f) < 1.0f || ellipse(u, v, 0.16f, 0.52f, 0.24f, 0.10f) < 1.0f)
                c = {40, 132, 54, 255};
            const float px[6] = {0.0f, 0.31f, 0.31f, 0.0f, -0.31f, -0.31f};
            const float py[6] = {-0.34f, -0.16f, 0.20f, 0.38f, 0.20f, -0.16f};
            bool petal = false;
            for (int k = 0; k < 6; ++k)
                if (ellipse(u, v, px[k], py[k] - 0.02f, 0.20f, 0.20f) < 1.0f) petal = true;
            if (petal) c = mix({255, 252, 226, 255}, {255, 226, 128, 255}, std::clamp((v + 0.4f) * 0.8f, 0.0f, 1.0f));
            if (ellipse(u, v, 0.0f, 0.0f, 0.19f, 0.19f) < 1.0f)
                c = mix({255, 220, 88, 255}, {236, 160, 24, 255}, std::clamp((v + 0.18f) * 2.0f, 0.0f, 1.0f));
            break;
        }
        default: { // World Star (dark blue with a gold star).
            c = mix({62, 72, 204, 255}, {128, 92, 232, 255}, std::clamp((v + 1.0f) * 0.5f, 0.0f, 1.0f));
            const float su = u, sv = v - 0.02f;
            const float rr = std::sqrt(su * su + sv * sv);
            float ang = std::atan2(sv, su) + 1.5707963f;
            const float sector = 1.2566371f;
            ang = std::fmod(ang + 6.2831853f, sector);
            if (ang > sector * 0.5f) ang = sector - ang;
            const float outer = 0.66f, inner = 0.29f;
            const float bd = outer - (outer - inner) * (ang / (sector * 0.5f));
            if (rr < bd) c = mix({255, 234, 112, 255}, {246, 174, 28, 255}, std::clamp((sv + 0.6f) * 0.8f, 0.0f, 1.0f));
            if (rr < 0.11f) c = {255, 250, 210, 255};
            break;
        }
        }
        return c;
    }

    // Glossy circular world medallion: painted world scene inside a silver rim.
    // The locked variant keeps the same scene in pale silver-grey.
    SDL_Texture *world_icon_texture(int world, bool locked, float diameter) const {
        const float S = TEX_SCALE;
        const int pw = std::max(1, int(std::lround(diameter * S)));
        std::vector<Uint8> px(size_t(pw) * size_t(pw) * 4, 0);
        const float R = diameter * 0.5f, ring_w = diameter * 0.052f, inner = R - ring_w;
        for (int j = 0; j < pw; ++j) {
            const float y = (float(j) + 0.5f) / S;
            for (int i = 0; i < pw; ++i) {
                const float x = (float(i) + 0.5f) / S;
                const float dx = x - R, dy = y - R;
                const float r = std::sqrt(dx * dx + dy * dy);
                if (r > R + 0.35f) continue;
                const float cov = std::clamp((R + 0.35f - r) * S, 0.0f, 1.0f);
                if (cov <= 0.0f) continue;
                const float u = dx / R, v = dy / R;
                Rgba c;
                if (r > inner) {
                    // Silver/white glossy rim.
                    const float sheen = std::clamp(0.55f - 0.45f * v - 0.20f * u, 0.0f, 1.0f);
                    c = mix({176, 186, 204, 255}, {255, 255, 255, 255}, sheen);
                    if (locked) c = mix({188, 193, 204, 255}, {246, 248, 252, 255}, sheen * 0.85f);
                    const float edge = R - r;
                    if (edge < 0.55f) c = mix(c, {62, 68, 88, 255}, std::clamp(1.0f - edge / 0.55f, 0.0f, 1.0f) * 0.80f);
                    if (r - inner < 0.45f)
                        c = mix(c, {40, 44, 64, 255}, std::clamp(1.0f - (r - inner) / 0.45f, 0.0f, 1.0f) * 0.55f);
                } else {
                    const float k = R / inner;
                    Rgba art = world_art(world, std::clamp(u * k, -1.0f, 1.0f), std::clamp(v * k, -1.0f, 1.0f));
                    if (locked) {
                        const float lum = (0.30f * float(art.r) + 0.59f * float(art.g) + 0.11f * float(art.b)) / 255.0f;
                        art = mix({238, 241, 247, 255}, {156, 163, 178, 255}, std::clamp(lum, 0.0f, 1.0f));
                    }
                    c = art;
                    // Glossy highlight in the upper left and a soft shade at the bottom.
                    const float hx = u + 0.34f, hy = v + 0.44f;
                    const float gloss = std::exp(-(hx * hx * 2.1f + hy * hy * 2.6f));
                    c = mix(c, {255, 255, 255, 255}, gloss * (locked ? 0.22f : 0.34f));
                    const float shade = std::clamp((v - 0.30f) * 0.80f, 0.0f, 1.0f);
                    c = mix(c, {18, 24, 48, 255}, shade * (locked ? 0.10f : 0.16f));
                    const float isd = inner - r;
                    if (isd < 0.55f)
                        c = mix(c, {20, 28, 52, 255}, std::clamp(1.0f - isd / 0.55f, 0.0f, 1.0f) * 0.45f);
                }
                Uint8 *o = &px[(size_t(j) * pw + i) * 4];
                o[0] = c.r;
                o[1] = c.g;
                o[2] = c.b;
                o[3] = Uint8(std::lround(cov * 255.0f));
            }
        }
        return create_texture(pw, pw, px);
    }

    SDL_Texture *circle_shadow_texture(float size) const {
        const float S = TEX_SCALE;
        const int pw = std::max(1, int(std::lround(size * S)));
        std::vector<Uint8> px(size_t(pw) * size_t(pw) * 4, 0);
        const float R = size * 0.5f;
        for (int j = 0; j < pw; ++j) {
            const float y = (float(j) + 0.5f) / S - R;
            for (int i = 0; i < pw; ++i) {
                const float x = (float(i) + 0.5f) / S - R;
                const float r = std::sqrt(x * x + y * y);
                const float f = std::clamp(1.0f - r / R, 0.0f, 1.0f);
                const float a = 170.0f * f * f;
                if (a < 1.0f) continue;
                Uint8 *o = &px[(size_t(j) * pw + i) * 4];
                o[0] = 8;
                o[1] = 12;
                o[2] = 24;
                o[3] = Uint8(std::lround(std::min(a, 255.0f)));
            }
        }
        return create_texture(pw, pw, px);
    }

    SDL_Texture *ring_glow_texture(float size) const {
        const float S = TEX_SCALE;
        const int pw = std::max(1, int(std::lround(size * S)));
        std::vector<Uint8> px(size_t(pw) * size_t(pw) * 4, 0);
        const float R = size * 0.5f, ring = R * 0.84f, sigma = size * 0.042f;
        for (int j = 0; j < pw; ++j) {
            const float y = (float(j) + 0.5f) / S - R;
            for (int i = 0; i < pw; ++i) {
                const float x = (float(i) + 0.5f) / S - R;
                const float r = std::sqrt(x * x + y * y);
                const float d = r - ring;
                const float a = 240.0f * std::exp(-(d * d) / (2.0f * sigma * sigma));
                if (a < 1.0f) continue;
                Uint8 *o = &px[(size_t(j) * pw + i) * 4];
                o[0] = 255;
                o[1] = 216;
                o[2] = 96;
                o[3] = Uint8(std::lround(std::min(a, 255.0f)));
            }
        }
        return create_texture(pw, pw, px);
    }

    // Neutral rounded bar texture, tinted gold or silver for the honeycomb links.
    SDL_Texture *link_texture() const {
        const float S = TEX_SCALE, w = 64.0f, h = 12.0f;
        const int pw = std::max(1, int(std::lround(w * S))), ph = std::max(1, int(std::lround(h * S)));
        std::vector<Uint8> px(size_t(pw) * size_t(ph) * 4, 0);
        const float r = h * 0.5f;
        for (int j = 0; j < ph; ++j) {
            const float y = (float(j) + 0.5f) / S;
            const float t = y / h;
            for (int i = 0; i < pw; ++i) {
                const float x = (float(i) + 0.5f) / S;
                const float sd = sd_round_box(x, y, w, h, r);
                const float cov = std::clamp(0.5f - sd * S, 0.0f, 1.0f);
                if (cov <= 0.0f) continue;
                Rgba c = mix({255, 255, 255, 255}, {190, 190, 198, 255}, std::clamp(t, 0.0f, 1.0f));
                if (t < 0.32f) c = mix(c, {255, 255, 255, 255}, (0.32f - t) * 1.5f);
                const float edge = -sd;
                if (edge < 0.9f) c = mix(c, {112, 112, 122, 255}, std::clamp(1.0f - edge / 0.9f, 0.0f, 1.0f) * 0.55f);
                Uint8 *o = &px[(size_t(j) * pw + i) * 4];
                o[0] = c.r;
                o[1] = c.g;
                o[2] = c.b;
                o[3] = Uint8(std::lround(cov * 255.0f));
            }
        }
        return create_texture(pw, ph, px);
    }

    // Small gold star for the World Star label ("W" + star).
    SDL_Texture *star_badge_texture() const {
        const float SZ = 16.0f, S = TEX_SCALE;
        const int pw = std::max(1, int(std::lround(SZ * S)));
        std::vector<Uint8> px(size_t(pw) * size_t(pw) * 4, 0);
        const float pix = 2.0f / float(pw);
        for (int j = 0; j < pw; ++j) {
            const float dy = ((float(j) + 0.5f) / S - SZ * 0.5f) / (SZ * 0.5f);
            for (int i = 0; i < pw; ++i) {
                const float dx = ((float(i) + 0.5f) / S - SZ * 0.5f) / (SZ * 0.5f);
                const float rr = std::sqrt(dx * dx + dy * dy);
                float ang = std::atan2(dy, dx) + 1.5707963f;
                const float sector = 1.2566371f;
                ang = std::fmod(ang + 6.2831853f, sector);
                if (ang > sector * 0.5f) ang = sector - ang;
                const float bd = 0.86f - (0.86f - 0.38f) * (ang / (sector * 0.5f));
                const float cov_fill = std::clamp((bd - rr) / pix + 0.5f, 0.0f, 1.0f);
                const float cov_out = std::clamp((bd + 0.10f - rr) / pix + 0.5f, 0.0f, 1.0f);
                if (cov_out <= 0.0f) continue;
                const Rgba fill = mix({255, 242, 136, 255}, {246, 172, 30, 255}, std::clamp((dy + 0.8f) * 0.62f, 0.0f, 1.0f));
                const Rgba c = mix({92, 46, 4, 255}, fill, cov_fill);
                Uint8 *o = &px[(size_t(j) * pw + i) * 4];
                o[0] = c.r;
                o[1] = c.g;
                o[2] = c.b;
                o[3] = Uint8(std::lround(cov_out * 255.0f));
            }
        }
        return create_texture(pw, pw, px);
    }

    void ensure_textures(SDL_Renderer *renderer, float W, float H) {
        if (tex_renderer_ == renderer && std::fabs(tex_w_ - W) < 0.01f && std::fabs(tex_h_ - H) < 0.01f && tex_.button)
            return;
        release();
        renderer_ = renderer;
        tex_renderer_ = renderer;
        tex_w_ = W;
        tex_h_ = H;
        const Box b = button_box(W, H);
        const Box p = dialog_box(W, H);
        const Box ok = ok_box(W, H);
        const Box wb = world_button_box(W, H);
        const Box wp = world_panel_box(W, H);
        tex_.button = gold_button_texture(b.w, b.h);
        tex_.button_shadow = glow_texture(b.w, b.h, box_radius(b.h), 6.0f, {40, 22, 0, 150});
        tex_.button_glow = glow_texture(b.w, b.h, box_radius(b.h), 5.5f, {255, 206, 63, 105});
        tex_.shine = shine_texture(24.0f, std::max(10.0f, b.h - 10.0f));
        tex_.sparkle = sparkle_texture(22.0f);
        tex_.wm_button = white_button_texture(wb.w, wb.h);
        tex_.wm_shadow = glow_texture(wb.w, wb.h, box_radius(wb.h), 4.6f, {18, 26, 48, 130});
        tex_.wm_glow = glow_texture(wb.w, wb.h, box_radius(wb.h), 4.2f, {255, 208, 72, 130});
        tex_.wm_bracket = gold_bracket_texture();
        tex_.wm_globe = globe_texture(18.5f);
        tex_.wpanel = panel_texture(wp.w, wp.h);
        tex_.wpanel_shadow = glow_texture(wp.w, wp.h, 11.5f, 9.0f, {18, 10, 0, 175});
        tex_.wlink = link_texture();
        const float wd = world_radius(W, H) * 2.0f;
        for (int i = 0; i < WORLD_COUNT; ++i) {
            tex_.world_icon[i] = world_icon_texture(i, false, wd);
            tex_.world_icon_locked[i] = world_icon_texture(i, true, wd);
        }
        tex_.wshadow = circle_shadow_texture(wd + 12.0f * (H / 240.0f));
        tex_.wring = ring_glow_texture(wd + 16.0f * (H / 240.0f));
        tex_.star_badge = star_badge_texture();
        tex_.panel = panel_texture(p.w, p.h);
        tex_.panel_shadow = glow_texture(p.w, p.h, 11.5f, 9.0f, {20, 11, 0, 175});
        tex_.ok_button = gold_button_texture(ok.w, ok.h);
        tex_.ok_glow = glow_texture(ok.w, ok.h, box_radius(ok.h), 4.0f, {255, 209, 80, 170});
        tex_.button_font = alpha_texture(menu_font::BUTTON_FONT);
        tex_.small_font = alpha_texture(menu_font::SMALL_FONT);
    }

    static void drop(SDL_Texture *&t) {
        if (t) SDL_DestroyTexture(t);
        t = nullptr;
    }

    void release() {
        drop(tex_.button);
        drop(tex_.button_shadow);
        drop(tex_.button_glow);
        drop(tex_.shine);
        drop(tex_.sparkle);
        drop(tex_.panel);
        drop(tex_.panel_shadow);
        drop(tex_.ok_button);
        drop(tex_.ok_glow);
        drop(tex_.wm_button);
        drop(tex_.wm_shadow);
        drop(tex_.wm_glow);
        drop(tex_.wm_bracket);
        drop(tex_.wm_globe);
        drop(tex_.wpanel);
        drop(tex_.wpanel_shadow);
        drop(tex_.wlink);
        drop(tex_.wshadow);
        drop(tex_.wring);
        drop(tex_.star_badge);
        for (int i = 0; i < WORLD_COUNT; ++i) {
            drop(tex_.world_icon[i]);
            drop(tex_.world_icon_locked[i]);
        }
        drop(tex_.button_font);
        drop(tex_.small_font);
        tex_renderer_ = nullptr;
        tex_w_ = tex_h_ = 0.0f;
    }

    void draw_tex(SDL_Renderer *renderer, SDL_Texture *t, float x, float y, float w, float h, Uint8 alpha,
                  Rgba tint = {255, 255, 255, 255}) const {
        if (!t || alpha == 0) return;
        SDL_SetTextureColorMod(t, tint.r, tint.g, tint.b);
        SDL_SetTextureAlphaMod(t, Uint8(std::lround(float(alpha) * float(tint.a) / 255.0f)));
        SDL_FRect dst{x, y, w, h};
        SDL_RenderTexture(renderer, t, nullptr, &dst);
    }

    void draw_tex_rot(SDL_Renderer *renderer, SDL_Texture *t, float cx, float cy, float size, double angle, Rgba tint) const {
        if (!t || tint.a == 0) return;
        SDL_SetTextureColorMod(t, tint.r, tint.g, tint.b);
        SDL_SetTextureAlphaMod(t, tint.a);
        SDL_FRect dst{cx - size * 0.5f, cy - size * 0.5f, size, size};
        SDL_RenderTextureRotated(renderer, t, nullptr, &dst, angle, nullptr, SDL_FLIP_NONE);
    }

    void draw_tex_bar(SDL_Renderer *renderer, SDL_Texture *t, float cx, float cy, float len, float thick, float angle_deg,
                      Rgba tint, Uint8 alpha) const {
        if (!t || alpha == 0) return;
        SDL_SetTextureColorMod(t, tint.r, tint.g, tint.b);
        SDL_SetTextureAlphaMod(t, Uint8(std::lround(float(alpha) * float(tint.a) / 255.0f)));
        SDL_FRect dst{cx - len * 0.5f, cy - thick * 0.5f, len, thick};
        SDL_RenderTextureRotated(renderer, t, nullptr, &dst, double(angle_deg), nullptr, SDL_FLIP_NONE);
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

    void draw_text(SDL_Renderer *renderer, const menu_font::Font &f, SDL_Texture *tex, float em, const std::string &text,
                   float x, float baseline, Rgba c, float alpha_mul = 1.0f) const {
        if (!tex || alpha_mul <= 0.0f) return;
        const float scale = em / float(f.em);
        SDL_SetTextureColorMod(tex, c.r, c.g, c.b);
        SDL_SetTextureAlphaMod(tex, Uint8(std::lround(float(c.a) * std::clamp(alpha_mul, 0.0f, 1.0f))));
        float pen = x;
        for (unsigned char ch : text) {
            if (ch < 32 || ch > 126) continue;
            const menu_font::Glyph &g = f.glyphs[ch - 32];
            if (g.w > 0 && g.h > 0) {
                SDL_FRect src{float(g.x), float(g.y), float(g.w), float(g.h)};
                SDL_FRect dst{pen + float(g.bearing_x) * scale, baseline + float(g.bearing_y) * scale,
                              float(g.w) * scale, float(g.h) * scale};
                SDL_RenderTexture(renderer, tex, &src, &dst);
            }
            pen += g.advance * scale;
        }
    }

    void draw_text_centered(SDL_Renderer *renderer, const menu_font::Font &f, SDL_Texture *tex, float em,
                            const std::string &text, float cx, float baseline, Rgba c, float alpha_mul = 1.0f) const {
        const float w = text_width(f, em, text);
        draw_text(renderer, f, tex, em, text, std::floor(cx - w * 0.5f), baseline, c, alpha_mul);
    }

    void draw_button_label(SDL_Renderer *renderer, const std::string &text, const Box &b, float em, float alpha_mul) const {
        const float cap = float(menu_font::BUTTON_FONT.cap_height) * (em / float(menu_font::BUTTON_FONT.em));
        const float baseline = b.y + (b.h + cap) * 0.5f - 0.7f;
        const float w = text_width(menu_font::BUTTON_FONT, em, text);
        const float x = std::floor(b.x + (b.w - w) * 0.5f);
        const Rgba outline{82, 42, 0, Uint8(std::lround(255.0f * alpha_mul))};
        const Rgba fill{255, 252, 235, Uint8(std::lround(255.0f * alpha_mul))};
        static constexpr float O[][2] = {{-1.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, -1.0f}, {0.0f, 1.0f},
                                         {-0.72f, -0.72f}, {0.72f, -0.72f}, {-0.72f, 0.72f}, {0.72f, 0.72f}};
        for (const auto &o : O)
            draw_text(renderer, menu_font::BUTTON_FONT, tex_.button_font, em, text, x + o[0], baseline + o[1], outline,
                      alpha_mul);
        draw_text(renderer, menu_font::BUTTON_FONT, tex_.button_font, em, text, x, baseline, fill, alpha_mul);
    }

    void draw_button(SDL_Renderer *renderer, const Box &b, float t, bool hot) {
        const float pulse = 0.5f + 0.5f * std::sin(t * 2.4f);
        const float halo = (hot ? 0.95f : 0.55f) + 0.20f * pulse;
        draw_tex(renderer, tex_.button_shadow, b.x - 6.0f, b.y - 5.0f, b.w + 12.0f, b.h + 12.0f, 255);
        draw_tex(renderer, tex_.button_glow, b.x - 5.5f, b.y - 5.5f, b.w + 11.0f, b.h + 11.0f,
                 Uint8(std::lround(255.0f * std::clamp(halo, 0.0f, 1.0f))));
        const float grow = hot ? 1.5f : 0.0f;
        const Box db{b.x - grow, b.y - grow, b.w + grow * 2.0f, b.h + grow * 2.0f};
        draw_tex(renderer, tex_.button, db.x, db.y, db.w, db.h, 255);

        // Moving diagonal glint, kept safely inside the rounded ends.
        const float sweep_w = 32.0f * (b.w / 288.0f);
        const float cycle = std::fmod(t, 3.1f) / 3.1f;
        const float slide = cycle * 1.4f - 0.2f;
        const float sx = b.x + 22.0f + slide * (b.w - 44.0f - sweep_w);
        draw_tex(renderer, tex_.shine, sx, b.y + 5.0f, sweep_w, std::max(8.0f, b.h - 10.0f), 180);

        const float label_em = std::clamp(db.h * 0.42f, 11.0f, 29.0f);
        draw_button_label(renderer, "DLC", db, label_em, 1.0f);

        // Twinkling four-point sparkles around the gold rim.
        struct Sp {
            float x, y, size, speed, phase;
        };
        const Sp stars[4] = {
            {b.x + 18.0f, b.y + 3.0f, 12.5f, 2.3f, 0.3f},
            {b.x + b.w - 26.0f, b.y - 1.0f, 14.5f, 2.7f, 1.8f},
            {b.x + b.w - 15.0f, b.y + b.h - 8.0f, 10.5f, 2.0f, 3.4f},
            {b.x + 26.0f, b.y + b.h - 7.0f, 8.5f, 2.5f, 4.9f},
        };
        for (const Sp &s : stars) {
            const float tw = 0.5f + 0.5f * std::sin(t * s.speed + s.phase);
            const float a = 0.25f + 0.75f * std::pow(tw, 1.6f);
            const float sz = s.size * (0.72f + 0.38f * tw);
            draw_tex(renderer, tex_.sparkle, s.x - sz * 0.5f, s.y - sz * 0.5f, sz, sz,
                     Uint8(std::lround(255.0f * a)));
        }
    }

    void draw_world_label(SDL_Renderer *renderer, const std::string &text, float x, float baseline, float em) const {
        const Rgba outline{92, 46, 4, 255};
        const Rgba shadow{48, 24, 0, 190};
        const Rgba fill{255, 204, 30, 255};
        const Rgba shine{255, 240, 142, 230};
        draw_text(renderer, menu_font::BUTTON_FONT, tex_.button_font, em, text, x + 1.1f, baseline + 1.5f, shadow);
        static constexpr float O[][2] = {{-1.15f, 0.0f}, {1.15f, 0.0f}, {0.0f, -1.15f}, {0.0f, 1.15f},
                                         {-0.85f, -0.85f}, {0.85f, -0.85f}, {-0.85f, 0.85f}, {0.85f, 0.85f}};
        for (const auto &o : O)
            draw_text(renderer, menu_font::BUTTON_FONT, tex_.button_font, em, text, x + o[0], baseline + o[1], outline);
        draw_text(renderer, menu_font::BUTTON_FONT, tex_.button_font, em, text, x, baseline - 0.75f, shine);
        draw_text(renderer, menu_font::BUTTON_FONT, tex_.button_font, em, text, x, baseline, fill);
    }

    void draw_outlined_text(SDL_Renderer *renderer, float em, const std::string &text, float x, float baseline, Rgba fill,
                            Rgba outline, float alpha_mul, float outline_px) const {
        static constexpr float O[][2] = {{-1.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, -1.0f}, {0.0f, 1.0f},
                                         {-0.72f, -0.72f}, {0.72f, -0.72f}, {-0.72f, 0.72f}, {0.72f, 0.72f}};
        for (const auto &o : O)
            draw_text(renderer, menu_font::BUTTON_FONT, tex_.button_font, em, text, x + o[0] * outline_px,
                      baseline + o[1] * outline_px, outline, alpha_mul);
        draw_text(renderer, menu_font::BUTTON_FONT, tex_.button_font, em, text, x, baseline, fill, alpha_mul);
    }

    void draw_world_icon_label(SDL_Renderer *renderer, int world, bool unlocked, float cx, float cy, float r,
                               float fade) const {
        const float scale = r / 25.0f;
        const float em = 13.0f * scale;
        const float baseline = cy + r * 0.70f;
        const Rgba fill = unlocked ? Rgba{228, 249, 255, 255} : Rgba{236, 239, 245, 255};
        const Rgba outline = unlocked ? Rgba{14, 44, 104, 255} : Rgba{96, 102, 118, 255};
        if (world == 8) {
            // "W" followed by a small gold star, as on the native World Star icon.
            const float ww = text_width(menu_font::BUTTON_FONT, em, "W");
            const float ss = 10.5f * scale;
            const float gap = 1.6f * scale;
            const float total = ww + gap + ss;
            const float x = std::floor(cx - total * 0.5f);
            draw_outlined_text(renderer, em, "W", x, baseline, fill, outline, fade, 0.95f * scale);
            const float tcx = x + ww + gap + ss * 0.5f;
            const float tcy = baseline - 4.7f * scale;
            draw_tex(renderer, tex_.star_badge, tcx - ss * 0.5f, tcy - ss * 0.5f, ss, ss,
                     Uint8(std::lround(255.0f * fade)));
            return;
        }
        std::string text;
        if (world < 6) text = "W" + std::to_string(world + 1);
        else text = "W?";
        const float w = text_width(menu_font::BUTTON_FONT, em, text);
        draw_outlined_text(renderer, em, text, std::floor(cx - w * 0.5f), baseline, fill, outline, fade, 0.95f * scale);
    }

    void draw_world_map_button(SDL_Renderer *renderer, const Box &b, float t, bool hot) {
        const float pulse = 0.5f + 0.5f * std::sin(t * 3.0f);
        const float halo = (hot ? 1.0f : 0.55f) + 0.15f * pulse;
        draw_tex(renderer, tex_.wm_shadow, b.x - 4.5f, b.y - 4.0f, b.w + 9.0f, b.h + 8.0f, 255);
        draw_tex(renderer, tex_.wm_glow, b.x - 4.0f, b.y - 3.6f, b.w + 8.0f, b.h + 7.2f,
                 Uint8(std::lround(255.0f * std::clamp(halo, 0.0f, 1.0f))));
        const float grow = hot ? 1.0f : 0.0f;
        const Box db{b.x - grow, b.y - grow, b.w + grow * 2.0f, b.h + grow * 2.0f};
        draw_tex(renderer, tex_.wm_button, db.x, db.y, db.w, db.h, 255);

        const float bounce = hot ? std::sin(t * 4.2f) * 0.5f : 0.0f;
        const float bsize = 15.5f + (hot ? 1.1f + 0.4f * pulse : 0.0f);
        const float inset = 4.6f;
        const float lx = db.x + inset, rx = db.x + db.w - inset;
        const float ty = db.y + inset + bounce * 0.2f, by = db.y + db.h - inset + bounce * 0.2f;
        const Rgba btint{255, 255, 255, Uint8(hot ? 255 : 225)};
        draw_tex_rot(renderer, tex_.wm_bracket, lx, ty, bsize, 0.0, btint);
        draw_tex_rot(renderer, tex_.wm_bracket, rx, ty, bsize, 90.0, btint);
        draw_tex_rot(renderer, tex_.wm_bracket, rx, by, bsize, 180.0, btint);
        draw_tex_rot(renderer, tex_.wm_bracket, lx, by, bsize, 270.0, btint);

        const float label_em = 15.8f;
        const float cap = float(menu_font::BUTTON_FONT.cap_height) * (label_em / float(menu_font::BUTTON_FONT.em));
        const float baseline = db.y + (db.h + cap) * 0.5f - 0.6f + bounce;
        draw_world_label(renderer, "World", db.x + 19.0f, baseline, label_em);

        const float gs = 18.5f;
        const float gx = db.x + db.w - 38.0f;
        const float gy = db.y + (db.h - gs) * 0.5f + bounce * 0.4f;
        draw_tex(renderer, tex_.wm_globe, gx, gy, gs, gs, 255);
    }

    void render_world_panel(SDL_Renderer *renderer, float W, float H, Uint64 now) {
        const float t = float(now) * 0.001f;
        const float age = float(now - world_panel_started_) / 1000.0f;
        const float at = std::clamp(age / 0.16f, 0.0f, 1.0f);
        const float ease = 1.0f - (1.0f - at) * (1.0f - at) * (1.0f - at);
        const float fade = at;
        const float dy = (1.0f - ease) * 7.0f;
        const Box p = world_panel_box(W, H);
        const float ps = p.h / 220.0f;

        SDL_SetRenderDrawColor(renderer, 6, 10, 20, Uint8(std::lround(140.0f * fade)));
        SDL_FRect shade{0.0f, 0.0f, W, H};
        SDL_RenderFillRect(renderer, &shade);
        draw_tex(renderer, tex_.wpanel_shadow, p.x - 8.0f, p.y - 7.0f + dy, p.w + 16.0f, p.h + 16.0f,
                 Uint8(std::lround(190.0f * fade)));
        draw_tex(renderer, tex_.wpanel, p.x, p.y + dy, p.w, p.h, Uint8(std::lround(255.0f * fade)));

        const float cx = p.x + p.w * 0.5f;
        const Rgba ink{76, 40, 4, 255};
        const Rgba ink_soft{112, 70, 24, 255};
        draw_text_centered(renderer, menu_font::BUTTON_FONT, tex_.button_font, 16.5f * ps, "World Select", cx,
                           p.y + dy + 26.5f * ps, ink, fade);
        SDL_SetRenderDrawColor(renderer, 156, 105, 26, Uint8(std::lround(140.0f * fade)));
        SDL_FRect rule{p.x + 36.0f * ps, p.y + dy + 39.5f * ps, p.w - 72.0f * ps, 1.0f};
        SDL_RenderFillRect(renderer, &rule);

        bool unlocked[WORLD_COUNT];
        for (int i = 0; i < WORLD_COUNT; ++i) unlocked[i] = world_unlocked(i);

        // Honeycomb links behind the medallions: gold between open worlds, silver otherwise.
        for (const auto &lk : WORLD_LINKS) {
            float ax = 0.0f, ay = 0.0f, bx = 0.0f, by = 0.0f;
            world_icon_center(lk[0], W, H, ax, ay);
            world_icon_center(lk[1], W, H, bx, by);
            ay += dy;
            by += dy;
            const float dx = bx - ax, dyy = by - ay;
            const float len = std::sqrt(dx * dx + dyy * dyy);
            const float ang = std::atan2(dyy, dx) * 57.2957795f;
            const bool live = unlocked[lk[0]] && unlocked[lk[1]];
            const Rgba tint = live ? Rgba{255, 198, 48, 255} : Rgba{188, 194, 206, 255};
            draw_tex_bar(renderer, tex_.wlink, (ax + bx) * 0.5f, (ay + by) * 0.5f, len, 7.4f * ps, ang, tint,
                         Uint8(std::lround((live ? 235.0f : 190.0f) * fade)));
        }

        const float r = world_radius(W, H);
        float mx = 0.0f, my = 0.0f;
        const bool has_mouse = mouse_logical(mx, my);
        int hover = -1;
        if (has_mouse) {
            for (int i = 0; i < WORLD_COUNT; ++i) {
                float ix = 0.0f, iy = 0.0f;
                world_icon_center(i, W, H, ix, iy);
                const float ddx = mx - ix, ddy = my - (iy + dy);
                if (ddx * ddx + ddy * ddy <= r * r) {
                    hover = i;
                    break;
                }
            }
        }
        for (int i = 0; i < WORLD_COUNT; ++i) {
            float ix = 0.0f, iy = 0.0f;
            world_icon_center(i, W, H, ix, iy);
            iy += dy;
            const bool live = unlocked[i];
            const bool hl = live && (i == hover || i == world_focus_);
            const float ir = r * (hl ? 1.06f : 1.0f);
            const float sh = 2.0f * r + 12.0f * ps;
            draw_tex(renderer, tex_.wshadow, ix - sh * 0.5f, iy - sh * 0.5f + 2.4f * ps, sh, sh,
                     Uint8(std::lround(170.0f * fade)));
            if (hl) {
                const float rg = 2.0f * r + 16.0f * ps;
                const float pulse = 0.5f + 0.5f * std::sin(t * 5.0f);
                draw_tex(renderer, tex_.wring, ix - rg * 0.5f, iy - rg * 0.5f, rg, rg,
                         Uint8(std::lround((170.0f + 55.0f * pulse) * fade)));
            }
            SDL_Texture *icon = live ? tex_.world_icon[i] : tex_.world_icon_locked[i];
            draw_tex(renderer, icon, ix - ir, iy - ir, ir * 2.0f, ir * 2.0f, Uint8(std::lround(255.0f * fade)));
            draw_world_icon_label(renderer, i, live, ix, iy, r, fade);
        }
        draw_text_centered(renderer, menu_font::SMALL_FONT, tex_.small_font, 8.6f * ps, "A: Travel    B: Back", cx,
                           p.y + dy + p.h - 10.0f * ps, ink_soft, fade);
    }
};

} // namespace frontend
