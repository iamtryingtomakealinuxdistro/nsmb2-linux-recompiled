#pragma once

// First-launch ROM prompt for NSMB2.
//
// The game is shipped without the game image: when no ROM is configured yet
// (and no NSMB2-EUR.cxi sits next to the program), this window asks the player
// to select their own decrypted European cartridge image (.3ds, .cci or .cxi).
// It uses the same gold-framed panel and glossy button style as the in-game
// menus and checks the title id before accepting the file.
#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "log.h"
#include "menu_font_data.h"

namespace rom_prompt {

namespace menu_font = frontend::menu_font;

namespace detail {

constexpr float TEX_SCALE = 3.0f;

struct Rgba {
    Uint8 r, g, b, a;
};

struct Box {
    float x, y, w, h;
};

inline Rgba mix(Rgba a, Rgba b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    auto c = [t](Uint8 x, Uint8 y) { return Uint8(std::lround(float(x) + (float(y) - float(x)) * t)); };
    return {c(a.r, b.r), c(a.g, b.g), c(a.b, b.b), c(a.a, b.a)};
}

inline float sd_round_box(float x, float y, float w, float h, float r) {
    const float cx = w * 0.5f, cy = h * 0.5f;
    const float qx = std::abs(x - cx) - (cx - r);
    const float qy = std::abs(y - cy) - (cy - r);
    const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
}

inline SDL_Texture *create_texture(SDL_Renderer *renderer, int w, int h, const std::vector<Uint8> &rgba) {
    if (!renderer || w <= 0 || h <= 0) return nullptr;
    SDL_Texture *t = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
    if (!t) return nullptr;
    SDL_UpdateTexture(t, nullptr, rgba.data(), w * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
    return t;
}

inline SDL_Texture *alpha_texture(SDL_Renderer *renderer, const menu_font::Font &f) {
    const size_t count = size_t(f.atlas_w) * size_t(f.atlas_h);
    std::vector<Uint8> rgba(count * 4);
    for (size_t i = 0; i < count; ++i) {
        rgba[i * 4 + 0] = 255;
        rgba[i * 4 + 1] = 255;
        rgba[i * 4 + 2] = 255;
        rgba[i * 4 + 3] = f.pixels[i];
    }
    return create_texture(renderer, f.atlas_w, f.atlas_h, rgba);
}

// Soft glow/shadow around a rounded box, in logical pixels.
inline SDL_Texture *make_glow(SDL_Renderer *renderer, float w, float h, float radius, float spread, Rgba color) {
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
    return create_texture(renderer, pw, ph, px);
}

// Deep blue backdrop with a soft light from the upper left and faint diagonal bands.
inline SDL_Texture *background_texture(SDL_Renderer *renderer, float w, float h) {
    const float S = 2.0f;
    const int pw = std::max(1, int(std::lround(w * S))), ph = std::max(1, int(std::lround(h * S)));
    std::vector<Uint8> px(size_t(pw) * size_t(ph) * 4, 0);
    for (int j = 0; j < ph; ++j) {
        const float y = (float(j) + 0.5f) / S;
        const float t = y / h;
        for (int i = 0; i < pw; ++i) {
            const float x = (float(i) + 0.5f) / S;
            Rgba c = mix({10, 28, 72, 255}, {26, 94, 182, 255}, t);
            const float dx = (x - w * 0.28f) / (w * 0.55f);
            const float dy = (y - h * 0.12f) / (h * 0.70f);
            const float glow = std::exp(-(dx * dx + dy * dy));
            c = mix(c, {96, 176, 255, 255}, glow * 0.34f);
            const float stripe = std::fmod((x + y) / 46.0f, 1.0f);
            if (stripe < 0.16f) c = mix(c, {190, 226, 255, 255}, 0.055f);
            const float vig = std::clamp((t - 0.68f) / 0.32f, 0.0f, 1.0f);
            c = mix(c, {4, 10, 28, 255}, vig * 0.42f);
            Uint8 *o = &px[(size_t(j) * pw + i) * 4];
            o[0] = c.r;
            o[1] = c.g;
            o[2] = c.b;
            o[3] = 255;
        }
    }
    return create_texture(renderer, pw, ph, px);
}

// Gold-framed cream panel with corner rivets, matching the in-game menus.
inline SDL_Texture *panel_texture(SDL_Renderer *renderer, float w, float h) {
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
    return create_texture(renderer, pw, ph, px);
}

// Glossy gold button, matching the DLC button on the main menu.
inline SDL_Texture *gold_button_texture(SDL_Renderer *renderer, float w, float h) {
    const float S = TEX_SCALE;
    const int pw = std::max(1, int(std::lround(w * S))), ph = std::max(1, int(std::lround(h * S)));
    std::vector<Uint8> px(size_t(pw) * size_t(ph) * 4, 0);
    const float r = std::min(h * 0.33f, 13.0f);
    for (int j = 0; j < ph; ++j) {
        const float y = (float(j) + 0.5f) / S;
        const float t = y / h;
        for (int i = 0; i < pw; ++i) {
            const float x = (float(i) + 0.5f) / S;
            const float sd = sd_round_box(x, y, w, h, r);
            const float cov = std::clamp(0.5f - sd * S, 0.0f, 1.0f);
            if (cov <= 0.0f) continue;
            Rgba c;
            if (t < 0.40f) c = mix({255, 249, 201, 255}, {255, 218, 76, 255}, t / 0.40f);
            else if (t < 0.72f) c = mix({255, 218, 76, 255}, {250, 179, 22, 255}, (t - 0.40f) / 0.32f);
            else c = mix({250, 179, 22, 255}, {200, 112, 4, 255}, (t - 0.72f) / 0.28f);
            const float dx = (x - w * 0.27f) / (w * 0.34f);
            const float dy2 = (y - h * 0.28f) / (h * 0.34f);
            const float hi = std::exp(-(dx * dx + dy2 * dy2));
            c = mix(c, {255, 255, 230, 255}, hi * 0.34f);
            const float edge = -sd;
            if (edge < 2.15f) {
                const float rim = std::clamp(1.0f - edge / 1.45f, 0.0f, 1.0f);
                const float ridge = std::exp(-std::pow((edge - 2.05f) / 0.75f, 2.0f));
                c = mix(c, {255, 250, 205, 255}, ridge * 0.72f);
                c = mix(c, {96, 49, 2, 255}, rim * 0.95f);
            }
            if (t < 0.47f && edge > 1.9f) {
                const float band = std::pow(1.0f - t / 0.47f, 1.35f);
                c = mix(c, {255, 255, 248, 255}, band * 0.58f);
            }
            const float bottom_shade = std::exp(-std::pow((t - 0.92f) / 0.10f, 2.0f));
            c = mix(c, {122, 63, 0, 255}, bottom_shade * 0.26f * std::clamp((edge - 1.4f) / 2.0f, 0.0f, 1.0f));
            Uint8 *o = &px[(size_t(j) * pw + i) * 4];
            o[0] = c.r;
            o[1] = c.g;
            o[2] = c.b;
            o[3] = Uint8(std::lround(cov * 255.0f));
        }
    }
    return create_texture(renderer, pw, ph, px);
}

inline void draw_tex(SDL_Renderer *renderer, SDL_Texture *t, float x, float y, float w, float h, Uint8 alpha) {
    if (!t || alpha == 0) return;
    SDL_SetTextureAlphaMod(t, alpha);
    SDL_FRect dst{x, y, w, h};
    SDL_RenderTexture(renderer, t, nullptr, &dst);
}

inline float text_width(const menu_font::Font &f, float em, const std::string &text) {
    const float scale = em / float(f.em);
    float w = 0.0f;
    for (unsigned char ch : text) {
        if (ch < 32 || ch > 126) continue;
        w += f.glyphs[ch - 32].advance * scale;
    }
    return w;
}

inline void draw_text(SDL_Renderer *renderer, const menu_font::Font &f, SDL_Texture *tex, float em,
                      const std::string &text, float x, float baseline, Rgba c, Uint8 alpha = 255) {
    if (!tex || alpha == 0) return;
    const float scale = em / float(f.em);
    SDL_SetTextureColorMod(tex, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(tex, alpha);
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

inline void draw_text_centered(SDL_Renderer *renderer, const menu_font::Font &f, SDL_Texture *tex, float em,
                               const std::string &text, float cx, float baseline, Rgba c, Uint8 alpha = 255) {
    const float w = text_width(f, em, text);
    draw_text(renderer, f, tex, em, text, std::floor(cx - w * 0.5f), baseline, c, alpha);
}

inline bool valid_extension(const std::filesystem::path &image) {
    std::string ext = image.extension().string();
    for (char &ch : ext) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return ext == ".3ds" || ext == ".cci" || ext == ".cxi";
}

} // namespace detail

// Shows the prompt and returns the selected ROM path, or an empty string when
// the player quits. `accepted` checks that a chosen file is a usable cartridge
// image (right title and revision); rejected files stay in the prompt with an
// explanation under the button.
inline std::string show(const std::function<bool(const std::filesystem::path &)> &accepted) {
    using namespace detail;
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) return {};

    SDL_Window *window = SDL_CreateWindow("New Super Mario Bros. 2", 800, 480,
                                          SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return {};
    }
    SDL_Renderer *renderer = SDL_CreateRenderer(window, nullptr);
    if (!renderer) renderer = SDL_CreateRenderer(window, "software");
    if (!renderer) {
        SDL_DestroyWindow(window);
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return {};
    }
    SDL_SetRenderVSync(renderer, 1);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderLogicalPresentation(renderer, 400, 240, SDL_LOGICAL_PRESENTATION_LETTERBOX);

    const Box box_panel{36.0f, 22.0f, 328.0f, 196.0f};
    const Box box_button{128.0f, 124.0f, 144.0f, 32.0f};

    SDL_Texture *bg = background_texture(renderer, 400.0f, 240.0f);
    SDL_Texture *panel = panel_texture(renderer, box_panel.w, box_panel.h);
    SDL_Texture *panel_shadow = make_glow(renderer, box_panel.w, box_panel.h, 11.5f, 9.0f, {10, 14, 34, 190});
    SDL_Texture *button = gold_button_texture(renderer, box_button.w, box_button.h);
    SDL_Texture *button_shadow = make_glow(renderer, box_button.w, box_button.h, std::min(box_button.h * 0.33f, 13.0f),
                                           5.0f, {40, 22, 0, 150});
    SDL_Texture *button_glow = make_glow(renderer, box_button.w, box_button.h, std::min(box_button.h * 0.33f, 13.0f),
                                         5.5f, {255, 206, 63, 125});
    SDL_Texture *font_button = alpha_texture(renderer, menu_font::BUTTON_FONT);
    SDL_Texture *font_small = alpha_texture(renderer, menu_font::SMALL_FONT);

    std::string error;
    std::string chosen;
    bool hover = false;
    bool finished = false;
    bool quit = false;
    const Uint64 started = SDL_GetTicks();

    auto open_dialog = [&]() {
        struct Selection {
            std::atomic<bool> done{false};
            std::string path, error;
            bool failed = false;
        } selection;
        static SDL_DialogFileFilter filters[] = {
            {"European ROM (*.3ds, *.cci, *.cxi)", "3ds;cci;cxi"}
        };
        SDL_PropertiesID props = SDL_CreateProperties();
        if (!props ||
            !SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, filters) ||
            !SDL_SetNumberProperty(props, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, 1) ||
            !SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, window) ||
            !SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_TITLE_STRING,
                                   "Select your New Super Mario Bros. 2 ROM") ||
            !SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_ACCEPT_STRING, "Select ROM")) {
            error = "Could not open the file picker. Is a desktop session running?";
            if (props) SDL_DestroyProperties(props);
            return;
        }
        SDL_ShowFileDialogWithProperties(SDL_FILEDIALOG_OPENFILE, [](void *userdata, const char *const *files, int) {
            auto &result = *static_cast<Selection *>(userdata);
            if (!files) {
                result.failed = true;
                result.error = SDL_GetError();
            } else if (*files) {
                result.path = *files;
            }
            result.done.store(true, std::memory_order_release);
        }, &selection, props);
        SDL_DestroyProperties(props);
        while (!selection.done.load(std::memory_order_acquire)) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_EVENT_QUIT) {
                    quit = true;
                    finished = true;
                    return;
                }
            }
            SDL_Delay(10);
        }
        if (selection.failed) {
            error = "Could not open the file picker: " + selection.error;
            return;
        }
        if (selection.path.empty()) return; // cancelled
        const std::filesystem::path image = std::filesystem::u8path(selection.path);
        if (!valid_extension(image) || !accepted(image)) {
            error = "That file is not the supported European original revision (CTR-P-ABEP).";
            LOG("rom prompt: rejected %s", selection.path.c_str());
            return;
        }
        chosen = selection.path;
        finished = true;
    };

    while (!finished) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_EVENT_QUIT:
                quit = true;
                finished = true;
                break;
            case SDL_EVENT_KEY_DOWN:
                if (e.key.repeat) break;
                if (e.key.key == SDLK_ESCAPE) {
                    quit = true;
                    finished = true;
                } else if (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER || e.key.key == SDLK_SPACE) {
                    open_dialog();
                }
                break;
            case SDL_EVENT_MOUSE_MOTION:
            case SDL_EVENT_MOUSE_BUTTON_DOWN: {
                const float wx = e.type == SDL_EVENT_MOUSE_MOTION ? e.motion.x : e.button.x;
                const float wy = e.type == SDL_EVENT_MOUSE_MOTION ? e.motion.y : e.button.y;
                float lx = 0.0f, ly = 0.0f;
                if (SDL_RenderCoordinatesFromWindow(renderer, wx, wy, &lx, &ly)) {
                    const bool inside = lx >= box_button.x && lx <= box_button.x + box_button.w &&
                                        ly >= box_button.y && ly <= box_button.y + box_button.h;
                    hover = inside;
                    if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT && inside)
                        open_dialog();
                }
                break;
            }
            default:
                break;
            }
        }
        if (finished) break;

        const Uint64 now = SDL_GetTicks();
        const float age = float(now - started) / 1000.0f;
        const float at = std::clamp(age / 0.16f, 0.0f, 1.0f);
        const float ease = 1.0f - (1.0f - at) * (1.0f - at) * (1.0f - at);
        const float fade = at;
        const float dy = (1.0f - ease) * 7.0f;
        const float t = float(now) * 0.001f;
        const Uint8 a_page = Uint8(std::lround(255.0f * fade));

        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        draw_tex(renderer, bg, 0.0f, 0.0f, 400.0f, 240.0f, a_page);

        const float px = box_panel.x, py = box_panel.y + dy;
        draw_tex(renderer, panel_shadow, px - 8.0f, py - 7.0f, box_panel.w + 16.0f, box_panel.h + 16.0f,
                 Uint8(std::lround(190.0f * fade)));
        draw_tex(renderer, panel, px, py, box_panel.w, box_panel.h, a_page);

        const float cx = px + box_panel.w * 0.5f;
        const Rgba ink{76, 40, 4, 255};
        const Rgba ink_soft{112, 70, 24, 255};
        draw_text_centered(renderer, menu_font::BUTTON_FONT, font_button, 19.0f, "Insert NSMB2 ROM", cx,
                           py + 37.0f, ink, a_page);
        SDL_SetRenderDrawColor(renderer, 156, 105, 26, Uint8(std::lround(140.0f * fade)));
        SDL_FRect rule{px + 36.0f, py + 47.5f, box_panel.w - 72.0f, 1.0f};
        SDL_RenderFillRect(renderer, &rule);
        draw_text_centered(renderer, menu_font::SMALL_FONT, font_small, 9.8f,
                           "Select your decrypted European game image to start.", cx, py + 66.0f, ink, a_page);
        draw_text_centered(renderer, menu_font::SMALL_FONT, font_small, 8.8f,
                           ".3ds, .cci or .cxi  -  CTR-P-ABEP, original revision", cx, py + 80.0f, ink_soft, a_page);

        const Box b{box_button.x, box_button.y + dy, box_button.w, box_button.h};
        const float pulse = 0.5f + 0.5f * std::sin(t * 2.6f);
        const float halo = (hover ? 1.0f : 0.58f) + 0.16f * pulse;
        draw_tex(renderer, button_shadow, b.x - 5.0f, b.y - 4.0f, b.w + 10.0f, b.h + 9.0f,
                 Uint8(std::lround(200.0f * fade)));
        draw_tex(renderer, button_glow, b.x - 5.0f, b.y - 4.5f, b.w + 10.0f, b.h + 9.0f,
                 Uint8(std::lround(255.0f * std::clamp(halo, 0.0f, 1.0f) * fade)));
        const float grow = hover ? 1.0f : 0.0f;
        draw_tex(renderer, button, b.x - grow, b.y - grow, b.w + grow * 2.0f, b.h + grow * 2.0f, a_page);

        const float em = 14.2f;
        const float cap = float(menu_font::BUTTON_FONT.cap_height) * (em / float(menu_font::BUTTON_FONT.em));
        const float baseline = b.y + (b.h + cap) * 0.5f - 0.6f;
        const std::string label = "Select ROM...";
        const float lw = text_width(menu_font::BUTTON_FONT, em, label);
        const float lx = std::floor(b.x + (b.w - lw) * 0.5f);
        static constexpr float O[][2] = {{-1.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, -1.0f}, {0.0f, 1.0f},
                                         {-0.72f, -0.72f}, {0.72f, -0.72f}, {-0.72f, 0.72f}, {0.72f, 0.72f}};
        for (const auto &o : O)
            draw_text(renderer, menu_font::BUTTON_FONT, font_button, em, label, lx + o[0], baseline + o[1],
                      {82, 42, 0, 255}, a_page);
        draw_text(renderer, menu_font::BUTTON_FONT, font_button, em, label, lx, baseline, {255, 252, 235, 255}, a_page);

        if (!error.empty())
            draw_text_centered(renderer, menu_font::SMALL_FONT, font_small, 8.8f, error, cx, py + 169.0f,
                               {168, 34, 22, 255}, a_page);
        draw_text_centered(renderer, menu_font::SMALL_FONT, font_small, 8.4f,
                           "Enter or click: Select ROM      Esc: Quit", cx, py + 183.0f, ink_soft, a_page);

        SDL_RenderPresent(renderer);
        SDL_Delay(16);
    }

    SDL_DestroyTexture(bg);
    SDL_DestroyTexture(panel);
    SDL_DestroyTexture(panel_shadow);
    SDL_DestroyTexture(button);
    SDL_DestroyTexture(button_shadow);
    SDL_DestroyTexture(button_glow);
    SDL_DestroyTexture(font_button);
    SDL_DestroyTexture(font_small);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return quit ? std::string{} : chosen;
}

} // namespace rom_prompt
