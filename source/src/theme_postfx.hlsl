// Full-screen theme post-processing for NSMB2: anime cel shading and a
// realistic photographic look for the world map. Runs on the SDL GPU device
// that already owns the LCD frame textures. Kept to five texture samples per
// pixel so it stays cheap at high output sizes.

[[vk::combinedImageSampler]] Texture2D<float4> Source : register(t0, space2);
[[vk::combinedImageSampler]] SamplerState Filter : register(s0, space2);

cbuffer PostParams : register(b0, space3) {
    // xy: output size, z: effect (1 anime, 2 realistic map), w: time in seconds
    float4 SizeTime;
    // xy: source frame size (for the texel step of the outline and blur)
    float4 SrcSize;
};

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 p = float2((id << 1) & 2, id & 2);
    return float4(p * 2.0 - 1.0, 0.0, 1.0);
}

float luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }

float4 ps_main(float4 position : SV_Position) : SV_Target0 {
    const float2 size = max(SizeTime.xy, float2(1.0, 1.0));
    const float2 src = max(SrcSize.xy, float2(1.0, 1.0));
    const float2 texel = 1.0 / src;
    const float2 uv = position.xy / size;
    const int effect = int(SizeTime.z + 0.5);
    const float t = SizeTime.w;

    const float3 c = Source.SampleLevel(Filter, uv, 0).rgb;
    const float3 nL = Source.SampleLevel(Filter, uv + float2(-texel.x, 0.0), 0).rgb;
    const float3 nR = Source.SampleLevel(Filter, uv + float2(texel.x, 0.0), 0).rgb;
    const float3 nU = Source.SampleLevel(Filter, uv + float2(0.0, -texel.y), 0).rgb;
    const float3 nD = Source.SampleLevel(Filter, uv + float2(0.0, texel.y), 0).rgb;
    const float3 blur = (nL + nR + nU + nD) * 0.25;
    const float l = luma(c);

    if (effect == 1) {
        // ---- Anime: saturated cel shading, vivid sky/grass and ink outlines ----
        const float gx = luma(nR) - luma(nL);
        const float gy = luma(nD) - luma(nU);
        const float edge = sqrt(gx * gx + gy * gy);
        const float ink = smoothstep(0.10, 0.34, edge);

        float3 col = lerp(float3(l, l, l), c, 1.62);
        // Soft colour bands give a painted cel look without harsh posterisation.
        float3 bands = floor(saturate(col) * 6.0 + 0.5) / 6.0;
        col = lerp(col, bands, 0.36);

        // Vivid anime sky: blue-dominant pixels in the upper part of the frame.
        const float skyMask = smoothstep(0.015, 0.22, c.b - max(c.r, c.g)) * (1.0 - smoothstep(0.42, 0.72, uv.y));
        const float3 skyA = float3(0.10, 0.48, 0.98);
        const float3 skyB = float3(0.50, 0.84, 1.0);
        const float3 animeSky = lerp(skyA, skyB, saturate(uv.y * 1.8)) + float3(0.0, 0.04, 0.05);
        col = lerp(col, lerp(col, animeSky, 0.58), skyMask * 0.85);

        // Lush anime greens for ground and foliage.
        const float grassMask = smoothstep(0.025, 0.20, c.g - max(c.r, c.b));
        col = lerp(col, col * float3(0.90, 1.14, 0.86), grassMask * 0.95);

        // Warm painted sunlight on bright highlights.
        col += float3(0.075, 0.055, 0.0) * smoothstep(0.55, 0.92, l) * (1.0 - skyMask);
        // Dark indigo ink outline around shapes.
        col = lerp(col, float3(0.075, 0.060, 0.115), ink * 0.78);

        // Cheap anime bloom from the four-neighbour blur.
        const float bloom = smoothstep(0.62, 0.94, luma(blur));
        col += blur * bloom * 0.42;
        // Tiny pastel sparkle glints on the brightest pixels.
        col += float3(0.10, 0.08, 0.11) * smoothstep(0.88, 0.99, l);
        return float4(saturate(col), 1.0);
    }

    // ---- Realistic: filmic tone, natural grade, clarity, bloom, lens look ----
    float3 col = c + (c - blur) * 0.55;
    col = saturate(col);
    // ACES filmic curve.
    const float3 film = saturate((col * (2.51 * col + 0.03)) / (col * (2.43 * col + 0.59) + 0.14));
    col = lerp(col, film, 0.58);
    const float fl = luma(col);
    col = lerp(float3(fl, fl, fl), col, 1.06);
    // Cool teal shadows, warm sunlight highlights.
    col += float3(-0.018, 0.006, 0.026) * (1.0 - smoothstep(0.0, 0.48, fl));
    col += float3(0.038, 0.020, -0.010) * smoothstep(0.42, 0.94, fl);
    // Local clarity from the neighbour blur.
    col += (col - blur) * 0.22 * (1.0 - fl * 0.45);

    // Lens bloom on bright areas (reuses the neighbour blur).
    const float glow = smoothstep(0.68, 0.98, luma(blur));
    col += blur * glow * 0.34;

    // Tilt-shift depth of field: sharp middle band, soft top and bottom corners.
    const float focus = smoothstep(0.10, 0.34, uv.y) * (1.0 - smoothstep(0.70, 0.94, uv.y));
    const float3 soft = (c + nL + nR + nU + nD) * 0.2;
    col = lerp(soft, col, 0.18 + 0.82 * focus);

    // Soft photographic vignette and subtle film grain.
    const float2 d = (uv - 0.5) * float2(1.0, 0.9);
    col *= 1.0 - 0.32 * smoothstep(0.30, 0.78, length(d) * 1.45);
    const float noise = frac(sin(dot(position.xy + t * 37.0, float2(12.9898, 78.233))) * 43758.5453) - 0.5;
    col += noise * 0.016;
    return float4(saturate(col), 1.0);
}
