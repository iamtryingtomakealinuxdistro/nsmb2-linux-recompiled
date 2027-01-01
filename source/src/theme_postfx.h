#pragma once

// Full-screen theme post-processing for NSMB2:
//   effect 1: Anime theme (cel bands, vivid sky and ground, ink outlines, bloom)
//   effect 2: Realistic world map (filmic grade, clarity, bloom, tilt-shift, vignette)
//
// On the GPU renderer, ThemePostFx renders the LCD frame through a SPIR-V
// shader into a texture on the same SDL_GPUDevice. The display loop wraps that
// texture exactly like the normal GPU frame. A small CPU fallback does the same
// look when the software renderer is active.
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>

#include "nsmb2_postfx.inc"

namespace frontend {

inline void theme_postfx_cpu(Uint8 *rgba, int w, int h, int effect, float time) {
    if (!rgba || w <= 1 || h <= 1 || effect <= 0) return;
    std::vector<Uint8> src(size_t(w) * size_t(h) * 4);
    std::memcpy(src.data(), rgba, src.size());
    auto at = [&](int x, int y, int c) {
        x = std::clamp(x, 0, w - 1), y = std::clamp(y, 0, h - 1);
        return float(src[(size_t(y) * size_t(w) + size_t(x)) * 4 + size_t(c)]) / 255.0f;
    };
    auto lum = [](float r, float g, float b) { return 0.299f * r + 0.587f * g + 0.114f * b; };
    auto put = [&](int x, int y, float r, float g, float b) {
        Uint8 *o = &rgba[(size_t(y) * size_t(w) + size_t(x)) * 4];
        o[0] = Uint8(std::lround(std::clamp(r, 0.0f, 1.0f) * 255.0f));
        o[1] = Uint8(std::lround(std::clamp(g, 0.0f, 1.0f) * 255.0f));
        o[2] = Uint8(std::lround(std::clamp(b, 0.0f, 1.0f) * 255.0f));
        o[3] = 255;
    };
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float r = at(x, y, 0), g = at(x, y, 1), b = at(x, y, 2);
            const float l = lum(r, g, b);
            const float u = (float(x) + 0.5f) / float(w), v = (float(y) + 0.5f) / float(h);
            float orr = r, og = g, ob = b;
            if (effect == 1) {
                const float lL = lum(at(x - 1, y, 0), at(x - 1, y, 1), at(x - 1, y, 2));
                const float lR = lum(at(x + 1, y, 0), at(x + 1, y, 1), at(x + 1, y, 2));
                const float lU = lum(at(x, y - 1, 0), at(x, y - 1, 1), at(x, y - 1, 2));
                const float lD = lum(at(x, y + 1, 0), at(x, y + 1, 1), at(x, y + 1, 2));
                const float lLU = lum(at(x - 1, y - 1, 0), at(x - 1, y - 1, 1), at(x - 1, y - 1, 2));
                const float lRU = lum(at(x + 1, y - 1, 0), at(x + 1, y - 1, 1), at(x + 1, y - 1, 2));
                const float lLD = lum(at(x - 1, y + 1, 0), at(x - 1, y + 1, 1), at(x - 1, y + 1, 2));
                const float lRD = lum(at(x + 1, y + 1, 0), at(x + 1, y + 1, 1), at(x + 1, y + 1, 2));
                const float gx = -lLU - 2.0f * lL - lLD + lRU + 2.0f * lR + lRD;
                const float gy = -lLU - 2.0f * lU - lRU + lLD + 2.0f * lD + lRD;
                const float edge = std::sqrt(gx * gx + gy * gy);
                const float ink = std::clamp((edge - 0.16f) / 0.36f, 0.0f, 1.0f);
                const float ink2 = ink * ink * (3.0f - 2.0f * ink);
                orr = l + (r - l) * 1.62f;
                og = l + (g - l) * 1.62f;
                ob = l + (b - l) * 1.62f;
                auto band = [](float c) { return std::floor(std::clamp(c, 0.0f, 1.0f) * 6.0f + 0.5f) / 6.0f; };
                orr = orr + (band(orr) - orr) * 0.36f;
                og = og + (band(og) - og) * 0.36f;
                ob = ob + (band(ob) - ob) * 0.36f;
                const float sky = std::clamp((b - std::max(r, g) - 0.015f) / 0.205f, 0.0f, 1.0f) *
                                  (1.0f - std::clamp((v - 0.42f) / 0.30f, 0.0f, 1.0f));
                const float sr = 0.10f + (0.50f - 0.10f) * std::clamp(v * 1.8f, 0.0f, 1.0f);
                const float sg = 0.48f + (0.84f - 0.48f) * std::clamp(v * 1.8f, 0.0f, 1.0f) + 0.04f;
                const float sb = 0.98f + (1.0f - 0.98f) * std::clamp(v * 1.8f, 0.0f, 1.0f) + 0.05f;
                orr += (sr - orr) * sky * 0.58f * 0.85f;
                og += (sg - og) * sky * 0.58f * 0.85f;
                ob += (sb - ob) * sky * 0.58f * 0.85f;
                const float grass = std::clamp((g - std::max(r, b) - 0.025f) / 0.175f, 0.0f, 1.0f);
                orr *= 1.0f - 0.10f * grass * 0.95f;
                og *= 1.0f + 0.14f * grass * 0.95f;
                ob *= 1.0f - 0.14f * grass * 0.95f;
                const float hi = std::clamp((l - 0.55f) / 0.37f, 0.0f, 1.0f) * (1.0f - sky);
                orr += 0.075f * hi, og += 0.055f * hi;
                orr += (0.075f - orr) * ink2 * 0.78f;
                og += (0.060f - og) * ink2 * 0.78f;
                ob += (0.115f - ob) * ink2 * 0.78f;
                const float br = (at(x + 3, y, 0) + at(x - 3, y, 0) + at(x, y + 3, 0) + at(x, y - 3, 0)) * 0.25f;
                const float bg = (at(x + 3, y, 1) + at(x - 3, y, 1) + at(x, y + 3, 1) + at(x, y - 3, 1)) * 0.25f;
                const float bb = (at(x + 3, y, 2) + at(x - 3, y, 2) + at(x, y + 3, 2) + at(x, y - 3, 2)) * 0.25f;
                const float bm = std::clamp((lum(br, bg, bb) - 0.64f) / 0.32f, 0.0f, 1.0f) * 0.38f;
                orr += br * bm, og += bg * bm, ob += bb * bm;
            } else {
                const float br = (at(x + 1, y, 0) + at(x - 1, y, 0) + at(x, y + 1, 0) + at(x, y - 1, 0)) * 0.25f;
                const float bg = (at(x + 1, y, 1) + at(x - 1, y, 1) + at(x, y + 1, 1) + at(x, y - 1, 1)) * 0.25f;
                const float bb = (at(x + 1, y, 2) + at(x - 1, y, 2) + at(x, y + 1, 2) + at(x, y - 1, 2)) * 0.25f;
                auto aces = [](float x) {
                    x = std::clamp(x + (x - 0.0f) * 0.0f, 0.0f, 1.0f);
                    const float y = std::clamp((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f), 0.0f, 1.0f);
                    return x + (y - x) * 0.58f;
                };
                orr = aces(std::clamp(r + (r - br) * 0.55f, 0.0f, 1.0f));
                og = aces(std::clamp(g + (g - bg) * 0.55f, 0.0f, 1.0f));
                ob = aces(std::clamp(b + (b - bb) * 0.55f, 0.0f, 1.0f));
                const float fl = lum(orr, og, ob);
                orr = fl + (orr - fl) * 1.06f, og = fl + (og - fl) * 1.06f, ob = fl + (ob - fl) * 1.06f;
                const float sh = 1.0f - std::clamp(fl / 0.48f, 0.0f, 1.0f);
                const float hi = std::clamp((fl - 0.42f) / 0.52f, 0.0f, 1.0f);
                orr += -0.018f * sh + 0.038f * hi;
                og += 0.006f * sh + 0.020f * hi;
                ob += 0.026f * sh - 0.010f * hi;
                const float br8r = (at(x + 2, y, 0) + at(x - 2, y, 0) + at(x, y + 2, 0) + at(x, y - 2, 0)) * 0.25f;
                const float br8g = (at(x + 2, y, 1) + at(x - 2, y, 1) + at(x, y + 2, 1) + at(x, y - 2, 1)) * 0.25f;
                const float br8b = (at(x + 2, y, 2) + at(x - 2, y, 2) + at(x, y + 2, 2) + at(x, y - 2, 2)) * 0.25f;
                const float cl = 0.22f * (1.0f - fl * 0.45f);
                orr += (orr - br8r) * cl, og += (og - br8g) * cl, ob += (ob - br8b) * cl;
                const float wm = std::clamp((lum(br8r, br8g, br8b) - 0.68f) / 0.30f, 0.0f, 1.0f) * 0.34f;
                orr += br8r * wm, og += br8g * wm, ob += br8b * wm;
                const float focus = std::clamp((v - 0.10f) / 0.24f, 0.0f, 1.0f) *
                                    (1.0f - std::clamp((v - 0.70f) / 0.24f, 0.0f, 1.0f));
                const float soft_m = 0.18f + 0.82f * focus;
                const float smr = (r + at(x + 3, y, 0) + at(x - 3, y, 0) + at(x, y + 3, 0) + at(x, y - 3, 0)) / 5.0f;
                const float smg = (g + at(x + 3, y, 1) + at(x - 3, y, 1) + at(x, y + 3, 1) + at(x, y - 3, 1)) / 5.0f;
                const float smb = (b + at(x + 3, y, 2) + at(x - 3, y, 2) + at(x, y + 3, 2) + at(x, y - 3, 2)) / 5.0f;
                orr = smr + (orr - smr) * soft_m;
                og = smg + (og - smg) * soft_m;
                ob = smb + (ob - smb) * soft_m;
                const float dx = (u - 0.5f), dy = (v - 0.5f) * 0.9f;
                const float vig = 1.0f - 0.32f * std::clamp((std::sqrt(dx * dx + dy * dy) * 1.45f - 0.30f) / 0.48f, 0.0f, 1.0f);
                orr *= vig, og *= vig, ob *= vig;
                const float n = std::fmod(std::sin((float(x) + time * 37.0f) * 12.9898f + float(y) * 78.233f) * 43758.5453f, 1.0f) - 0.5f;
                orr += n * 0.016f, og += n * 0.016f, ob += n * 0.016f;
            }
            put(x, y, orr, og, ob);
        }
    }
}

class ThemePostFx {
public:
    ThemePostFx() = default;
    ~ThemePostFx() { release(); }
    ThemePostFx(const ThemePostFx &) = delete;
    ThemePostFx &operator=(const ThemePostFx &) = delete;

    // Renders src through the selected effect into a cached output texture.
    // The post effect runs at a capped size (about 1080p) and the window scales
    // it to the display, so 4K/8K presets do not pay for extra shader pixels.
    // Returns null if the effect is unavailable; the caller then shows src directly.
    SDL_GPUTexture *apply(SDL_GPUDevice *device, SDL_GPUTexture *src, int w, int h, int effect, float time,
                          int *out_w = nullptr, int *out_h = nullptr) {
        if (!device || !src || w <= 0 || h <= 0 || effect <= 0) return nullptr;
        if (!ensure(device)) return nullptr;
        const int cap_w = 1920, cap_h = 1080;
        int ow = w, oh = h;
        if (w > cap_w || h > cap_h) {
            const float k = std::min(float(cap_w) / float(w), float(cap_h) / float(h));
            ow = std::max(1, int(std::lround(float(w) * k)));
            oh = std::max(1, int(std::lround(float(h) * k)));
        }
        const uint64_t key = (uint64_t(uint32_t(ow)) << 32) | uint32_t(oh);
        SDL_GPUTexture *out = outputs_[key];
        if (!out) {
            SDL_GPUTextureCreateInfo ci{};
            ci.type = SDL_GPU_TEXTURETYPE_2D;
            ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
            ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
            ci.width = uint32_t(ow);
            ci.height = uint32_t(oh);
            ci.layer_count_or_depth = 1;
            ci.num_levels = 1;
            ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
            out = SDL_CreateGPUTexture(device_, &ci);
            if (!out) return nullptr;
            outputs_[key] = out;
        }
        SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device_);
        if (!cmd) return nullptr;
        SDL_GPUColorTargetInfo ct{};
        ct.texture = out;
        ct.load_op = SDL_GPU_LOADOP_DONT_CARE;
        ct.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);
        if (!pass) {
            SDL_SubmitGPUCommandBuffer(cmd);
            return nullptr;
        }
        SDL_BindGPUGraphicsPipeline(pass, pipeline_);
        SDL_GPUTextureSamplerBinding bind{src, sampler_};
        SDL_BindGPUFragmentSamplers(pass, 0, &bind, 1);
        struct PostUniforms {
            float size_time[4];
            float src_size[4];
        } u{{float(ow), float(oh), float(effect), time}, {float(w), float(h), 0.0f, 0.0f}};
        SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof u);
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(pass);
        if (!SDL_SubmitGPUCommandBuffer(cmd)) return nullptr;
        if (out_w) *out_w = ow;
        if (out_h) *out_h = oh;
        return out;
    }

private:
    bool ensure(SDL_GPUDevice *device) {
        if (device_ == device && pipeline_ && sampler_) return true;
        release();
        device_ = device;
        if (!device_) return false;
        SDL_GPUShaderCreateInfo vi{};
        vi.code = nsmb2_postfx_vs;
        vi.code_size = sizeof nsmb2_postfx_vs;
        vi.entrypoint = "vs_main";
        vi.format = SDL_GPU_SHADERFORMAT_SPIRV;
        vi.stage = SDL_GPU_SHADERSTAGE_VERTEX;
        SDL_GPUShader *vs = SDL_CreateGPUShader(device_, &vi);
        SDL_GPUShaderCreateInfo fi{};
        fi.code = nsmb2_postfx_ps;
        fi.code_size = sizeof nsmb2_postfx_ps;
        fi.entrypoint = "ps_main";
        fi.format = SDL_GPU_SHADERFORMAT_SPIRV;
        fi.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
        fi.num_samplers = 1;
        fi.num_uniform_buffers = 1;
        SDL_GPUShader *fs = SDL_CreateGPUShader(device_, &fi);
        if (!vs || !fs) {
            if (vs) SDL_ReleaseGPUShader(device_, vs);
            if (fs) SDL_ReleaseGPUShader(device_, fs);
            return false;
        }
        SDL_GPUSamplerCreateInfo si{};
        si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        si.min_filter = si.mag_filter = SDL_GPU_FILTER_LINEAR;
        sampler_ = SDL_CreateGPUSampler(device_, &si);
        SDL_GPUColorTargetDescription color{};
        color.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        SDL_GPUGraphicsPipelineCreateInfo pi{};
        pi.vertex_shader = vs;
        pi.fragment_shader = fs;
        pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pi.target_info.color_target_descriptions = &color;
        pi.target_info.num_color_targets = 1;
        pipeline_ = SDL_CreateGPUGraphicsPipeline(device_, &pi);
        SDL_ReleaseGPUShader(device_, vs);
        SDL_ReleaseGPUShader(device_, fs);
        if (!sampler_ || !pipeline_) return false;
        return true;
    }

    void release() {
        if (device_) {
            for (auto &[key, tex] : outputs_)
                if (tex) SDL_ReleaseGPUTexture(device_, tex);
            if (pipeline_) SDL_ReleaseGPUGraphicsPipeline(device_, pipeline_);
            if (sampler_) SDL_ReleaseGPUSampler(device_, sampler_);
        }
        outputs_.clear();
        pipeline_ = nullptr;
        sampler_ = nullptr;
        device_ = nullptr;
    }

    SDL_GPUDevice *device_ = nullptr;
    SDL_GPUSampler *sampler_ = nullptr;
    SDL_GPUGraphicsPipeline *pipeline_ = nullptr;
    std::map<uint64_t, SDL_GPUTexture *> outputs_;
};

} // namespace frontend
