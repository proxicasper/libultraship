// Artist Hub screen effects for the Direct3D 11 backend: bloom, ambient occlusion, distance haze,
// colour grading, the sky and the blurred menu background, run on the finished game frame before
// it is shown. The passes are listed in postfx_passes.h.
#ifdef ENABLE_DX11

#include <cstring>
#include <memory>
#include <string>

#include <windows.h>
#include <wrl/client.h>

#include <dxgi1_3.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#include "fast/backends/gfx_direct3d_common.h"
#include "fast/backends/postfx_passes.h"
#include "spdlog/spdlog.h"

namespace Fast {
namespace {

// The same effects as the shader in gfx_opengl_postfx.cpp: keep them the same. One pixel shader is
// compiled per pass (PASS). In parts because Microsoft's compiler limits how long a string can be.
const char* kPostFxHlslSky = R"HLSL(
cbuffer PostFxCB : register(b3) {
    float4 P[24];
}
Texture2D uTex0 : register(t0);
Texture2D uTex1 : register(t1);
Texture2D uTex2 : register(t2);
Texture2D uTex3 : register(t3);
Texture2D uTex4 : register(t4);
Texture2D uTex5 : register(t5);
Texture2D uTex6 : register(t6);
SamplerState uLinear : register(s0);
SamplerState uNearest : register(s1);

// Row 0 is the top of the screen, so uv (0, 0) is the top left corner.
void VSMain(uint id : SV_VertexID, out float4 position : SV_Position, out float2 vUv : TEXCOORD0) {
    vUv = float2((id << 1) & 2, id & 2);
    position = float4(vUv.x * 2.0 - 1.0, 1.0 - vUv.y * 2.0, 0.0, 1.0);
}

float3 rgb2hsv(float3 c) {
    float4 K = float4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
    float4 p = lerp(float4(c.bg, K.wz), float4(c.gb, K.xy), step(c.b, c.g));
    float4 q = lerp(float4(p.xyw, c.r), float4(c.r, p.yzx), step(p.x, c.r));
    float d = q.x - min(q.w, q.y);
    float e = 1.0e-10;
    return float3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x);
}

float3 hsv2rgb(float3 c) {
    float4 K = float4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0);
    float3 p = abs(frac(c.xxx + K.xyz) * 6.0 - K.www);
    return c.z * lerp(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y);
}

float linearDepth(float d) {
    float zNear = P[2].z, zFar = P[2].w;
    return zNear * zFar / (zFar - clamp(d, 0.0, 1.0) * (zFar - zNear));
}

float3 box4(float2 uv) {
    float2 t = P[0].xy;
    float3 c = uTex0.SampleLevel(uLinear, uv + t * float2(-0.5, -0.5), 0.0).rgb;
    c += uTex0.SampleLevel(uLinear, uv + t * float2(0.5, -0.5), 0.0).rgb;
    c += uTex0.SampleLevel(uLinear, uv + t * float2(-0.5, 0.5), 0.0).rgb;
    c += uTex0.SampleLevel(uLinear, uv + t * float2(0.5, 0.5), 0.0).rgb;
    return c * 0.25;
}

// Horizon-style ambient occlusion from the depth buffer, in inverse-depth space so
// silhouettes don't darken the background behind them.
float ambientOcclusion(float2 uv, float2 fragCoord) {
    float d0 = uTex4.SampleLevel(uNearest, uv, 0.0).r;
    if (d0 >= 0.9999) {
        return 0.0;
    }
    float radius = P[2].y;
    float z0 = linearDepth(d0);
    float2 size;
    uTex4.GetDimensions(size.x, size.y);
    float2 px = 1.0 / size;
    float rpx = clamp(radius * 0.866 * size.y / z0, 2.0, 40.0);
    float a0 = 6.2831853 * frac(52.9829189 * frac(dot(fragCoord, float2(0.06711056, 0.00583715))));
    float iz0 = 1.0 / z0;
    float izR = 1.0 / linearDepth(uTex4.SampleLevel(uNearest, uv + float2(px.x, 0.0), 0.0).r);
    float izL = 1.0 / linearDepth(uTex4.SampleLevel(uNearest, uv - float2(px.x, 0.0), 0.0).r);
    float izU = 1.0 / linearDepth(uTex4.SampleLevel(uNearest, uv + float2(0.0, px.y), 0.0).r);
    float izD = 1.0 / linearDepth(uTex4.SampleLevel(uNearest, uv - float2(0.0, px.y), 0.0).r);
    float gx = (abs(izR - iz0) < abs(iz0 - izL)) ? (izR - iz0) : (iz0 - izL);
    float gy = (abs(izU - iz0) < abs(iz0 - izD)) ? (izU - iz0) : (iz0 - izD);
    float occ = 0.0;
    for (int i = 0; i < 12; i++) {
        float t = (float(i) + 0.5) / 12.0;
        float a = a0 + float(i) * 2.39996323;
        float2 off = float2(cos(a), sin(a)) * (rpx * sqrt(t));
        float izP = max(iz0 + gx * off.x + gy * off.y, 1.0e-6);
        float iz1 = 1.0 / linearDepth(uTex4.SampleLevel(uNearest, uv + off * px, 0.0).r);
        float dz = 1.0 / izP - 1.0 / iz1;
        occ += step(0.04 * iz0, iz1 - izP) * (1.0 - smoothstep(radius, radius * 2.5, dz));
    }
    return occ / 12.0;
}

// Procedural sky, drawn in place of the game's: a horizon-to-zenith gradient in the colours
// of the time of day, with clouds on a flat layer overhead that stay fixed as the camera turns.
float hash(float2 p) {
    return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453);
}

float valueNoise(float2 p) {
    float2 i = floor(p);
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(hash(i), hash(i + float2(1.0, 0.0)), f.x), lerp(hash(i + float2(0.0, 1.0)), hash(i + float2(1.0, 1.0)), f.x),
               f.y);
}

float fbm(float2 p) {
    float v = 0.0;
    float a = 0.5;
    for (int i = 0; i < 5; i++) {
        v += a * valueNoise(p);
        p = p * 2.03 + float2(17.0, 9.0);
        a *= 0.5;
    }
    return v;
}

// View direction (game space, +Y up) through a screen position. Row 0 is the top of the screen.
float3 viewDirection(float2 uv) {
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    return normalize(P[13].xyz + ndc.x * P[14].xyz + ndc.y * P[15].xyz);
}

float3 hash33(float3 p) {
    return frac(sin(float3(dot(p, float3(127.1, 311.7, 74.7)), dot(p, float3(269.5, 183.3, 246.1)),
                          dot(p, float3(113.5, 271.9, 124.6)))) * 43758.5453);
}

// One layer of stars: at most one per cell of a grid around the sky, checked over the 8 cells
// nearest the view direction so none are cut off at cell edges.
float starLayer(float3 d, float cells, float density, float radius) {
    float3 p = d * cells;
    float3 base = floor(p - 0.5);
    float light = 0.0;
    [loop] for (int i = 0; i < 8; i++) {
        float3 cell = base + float3(float(i & 1), float((i >> 1) & 1), float((i >> 2) & 1));
        float3 h = hash33(cell);
        if (h.x > density) {
            continue;
        }
        float3 star = normalize(cell + 0.2 + 0.6 * hash33(cell + 17.0));
        float ang = length(d - star);
        // Mostly faint stars, a few bright ones.
        float bright = 0.25 + 0.75 * h.y * h.y * h.y;
        float twinkle = 0.85 + 0.15 * sin(P[12].w * (1.5 + 3.0 * h.z) + h.y * 40.0);
        // The glow ends well inside the searched cells, so it is never cut off at a cell edge.
        float haloEnd = min(radius * 3.0, 0.4 / cells);
        float halo = 1.0 - smoothstep(0.0, haloEnd, ang);
        light += bright * twinkle * (1.0 - smoothstep(radius * 0.4, radius, ang) + 0.2 * halo * halo);
    }
    return light;
}

float3 drawSky(float3 d) {
    float e = clamp(d.y, 0.0, 1.0);
    float3 col = lerp(P[12].rgb, P[11].rgb, pow(e, 0.6));
    // Stars at night, fewer and fainter toward the horizon.
    float starsVis = P[16].w * smoothstep(0.0, 0.30, d.y);
    [branch] if (starsVis > 0.0) {
        float stars = starLayer(d, 45.0, 0.008, 0.0026) + 0.5 * starLayer(d, 110.0, 0.002, 0.0016);
        col += float3(1.0, 0.97, 0.94) * min(stars, 1.0) * 0.6 * starsVis;
    }
    // Sun, always the brightest thing in the sky: a blown-out white centre with a yellow-white
    // edge, a strong halo and a lens starburst (rays fixed to the screen), warmer while it is low.
    // It is drawn first, behind the clouds: it is in space and the clouds are not.
    float sunVis = P[17].w;
    float sunGlow = 0.0;
    float sunDisk = 0.0;
    float3 glowC = float3(1.0, 1.0, 1.0);
    if (sunVis > 0.0) {
        float3 sd = normalize(P[17].xyz);
        float ang = acos(clamp(dot(d, sd), -1.0, 1.0));
        float low = 1.0 - smoothstep(0.03, 0.40, sd.y);
        static const float radius = 0.07;
        // Yellow-white just outside the disk, paler further out; warmer while the sun is low.
        float3 nearC = lerp(float3(1.00, 0.93, 0.76), float3(1.00, 0.78, 0.45), low);
        float3 farC = lerp(float3(1.00, 0.97, 0.90), float3(1.00, 0.82, 0.56), low);
        glowC = lerp(nearC, farC, smoothstep(radius, radius * 4.0, ang));
        // Starburst: the angle around the sun on screen.
        float3 off = d - sd * dot(d, sd);
        float phi = atan2(dot(off, normalize(P[15].xyz)), dot(off, normalize(P[14].xyz)));
        float rays = pow(abs(cos(phi * 4.0)), 24.0) * exp(-ang / 0.20)
                   + 0.5 * pow(abs(cos(phi * 4.0 + 0.3927)), 36.0) * exp(-ang / 0.10);
        sunGlow = 1.10 * exp(-ang / 0.09) + 0.45 * exp(-ang / 0.20) + 0.20 * exp(-ang / 0.50) + 0.7 * rays;
        col = 1.0 - (1.0 - col) * (1.0 - clamp(glowC * sunGlow * sunVis, 0.0, 1.0));
        sunDisk = (1.0 - smoothstep(radius * 0.4, radius, ang)) * sunVis;
        col = lerp(col, float3(1.0, 1.0, 1.0), sunDisk);
        // The diffuse light that comes through cloud: a soft patch without the rays.
        sunGlow = (0.9 * exp(-ang / 0.12) + 0.35 * exp(-ang / 0.30)) * sunVis;
    }
    float cover = P[13].w;
    if (cover > 0.001 && d.y > 0.0) {
        float2 q = d.xz / (d.y + 0.08) * 1.2 + float2(0.020, 0.008) * P[12].w;
        float n = fbm(q);
        float dens = smoothstep(1.0 - cover, 1.25 - cover, n) * smoothstep(0.0, 0.12, d.y);
        float shade = 0.80 + 0.20 * smoothstep(0.35, 0.85, fbm(q * 1.7 + 3.1));
        float3 cloud = P[16].rgb * shade;
        // Clouds in front of the sun light up: its glow shows through as a bright patch and the
        // disk stays faintly visible, dimmer the thicker the cloud.
        cloud = 1.0 - (1.0 - cloud) * (1.0 - clamp(glowC * sunGlow * 0.55, 0.0, 1.0));
        cloud = lerp(cloud, float3(1.0, 1.0, 1.0), sunDisk * 0.35);
        col = lerp(col, cloud, dens * 0.9);
    }
    return col;
}

)HLSL";

const char* kPostFxHlslGrade = R"HLSL(
float3 grade(float3 c, float2 uv, float hud) {
    float keep = 1.0 - hud;
    float lum0 = dot(c, float3(0.299, 0.587, 0.114));
    c *= 1.0 + P[4].w * smoothstep(0.45, 0.95, lum0) * keep;
    // Time of day: warm highlights around dusk and dawn, purple shadows at night.
    float golden = P[6].x * keep;
    float gl0 = dot(c, float3(0.299, 0.587, 0.114));
    c *= lerp(float3(1.0, 1.0, 1.0), float3(1.10, 0.97, 0.80), smoothstep(0.35, 0.90, gl0) * golden);
    c *= lerp(float3(1.0, 1.0, 1.0), float3(0.95, 0.98, 1.04), (1.0 - smoothstep(0.05, 0.35, gl0)) * golden * 0.5);
    float night = P[3].w * keep;
    float nl = dot(c, float3(0.299, 0.587, 0.114));
    float3 purpleShadow = c * float3(1.12, 0.90, 1.35) + float3(0.015, 0.004, 0.040);
    c = lerp(c, purpleShadow, (1.0 - smoothstep(0.05, 0.50, nl)) * night);
    // Saturation, warmth, vignette.
    float lum = dot(c, float3(0.299, 0.587, 0.114));
    c = lerp(float3(lum, lum, lum), c, lerp(1.0, P[4].x, keep));
    float warm = P[4].y * keep;
    c *= float3(1.0 + warm, 1.0 + warm * 0.4, 1.0 - warm * 0.6);
    float2 q = uv - 0.5;
    c *= 1.0 - P[4].z * dot(q, q) * 2.0 * keep;
    // Per-hue tweaks.
    float sel = P[5].x * keep;
    float3 hsv = rgb2hsv(clamp(c, 0.0, 1.0));
    float hue = hsv.x;
    float sw = smoothstep(0.05, 0.20, hsv.y) * smoothstep(0.08, 0.25, hsv.z);
    float yw = (smoothstep(0.09, 0.14, hue) - smoothstep(0.22, 0.30, hue)) * sw;
    float gw = (smoothstep(0.22, 0.30, hue) - smoothstep(0.42, 0.50, hue)) * sw;
    hue += (-P[5].y * yw + 0.02 * gw) * sel;
    hsv.y *= 1.0 - (P[5].z * yw + 0.12 * gw) * sel;
    // Cleaner yellow shadows: a little more saturation and lift, nudged back to yellow.
    float ys = (smoothstep(0.09, 0.14, hsv.x) - smoothstep(0.22, 0.30, hsv.x)) * smoothstep(0.10, 0.30, hsv.y);
    float sh = 1.0 - smoothstep(0.12, 0.50, hsv.z);
    hue += 0.008 * ys * sh * sel;
    hsv.y *= 1.0 + 0.30 * ys * sh * sel;
    hsv.z *= 1.0 + 0.15 * ys * sh * sel;
    float rw = (1.0 - smoothstep(0.02, 0.06, hsv.x)) + smoothstep(0.94, 0.98, hsv.x);
    rw *= smoothstep(0.20, 0.40, hsv.y) * smoothstep(0.10, 0.30, hsv.z);
    hsv.y *= 1.0 + P[5].w * rw * sel;
    hsv.y = min(hsv.y, 1.0);
    hsv.z = min(hsv.z, 1.0);
    hsv.x = frac(hue);
    return hsv2rgb(hsv);
}

// Colour mixer band value: band i (0..7) of the 8 values starting at P[base].
float mixerBand(int base, int i) {
    return P[base + i / 4][i - (i / 4) * 4];
}

// Lightroom-style colour mixer. Each pixel's hue falls between two of the 8 band centres
// (red 0, orange 30, yellow 60, green 120, aqua 180, blue 240, purple 270, magenta 300 degrees)
// and takes their settings blended by how close it is. Greys are left alone.
float3 colourMixer(float3 c) {
    float3 hsv = rgb2hsv(max(c, float3(0.0, 0.0, 0.0)));
    static const float centres[9] = { 0.0, 30.0, 60.0, 120.0, 180.0, 240.0, 270.0, 300.0, 360.0 };
    float h = hsv.x * 360.0;
    int i = 0;
    for (int k = 0; k < 8; k++) {
        if (h >= centres[k]) {
            i = k;
        }
    }
    int j = i == 7 ? 0 : i + 1;
    float span = centres[i + 1] - centres[i];
    float t = smoothstep(0.0, 1.0, (h - centres[i]) / span);
    float hueAmt = lerp(mixerBand(18, i), mixerBand(18, j), t);
    float satAmt = lerp(mixerBand(20, i), mixerBand(20, j), t);
    float lumAmt = lerp(mixerBand(22, i), mixerBand(22, j), t);
    // Colourful pixels get the full change; near-greys barely any.
    float colourful = smoothstep(0.02, 0.25, hsv.y);
    // Hue: up to half the way to the neighbouring band (about 15-30 degrees).
    hsv.x = frac(hsv.x + hueAmt * 0.5 * span / 360.0 * colourful + 1.0);
    hsv.y = clamp(hsv.y * (1.0 + satAmt * colourful), 0.0, 1.0);
    hsv.z = max(hsv.z * (1.0 + 0.5 * lumAmt * colourful), 0.0);
    return hsv2rgb(hsv);
}

// Lightroom-style basic adjustments on the finished image.
float3 adjust(float3 c, float hud) {
    float keep = 1.0 - hud;
    float3 orig = c;
    c *= exp2(P[8].x);
    float temp = P[9].z, tint = P[9].w;
    c *= float3(1.0 + 0.20 * temp, 1.0, 1.0 - 0.20 * temp);
    c *= float3(1.0 + 0.10 * tint, 1.0 - 0.15 * tint, 1.0 + 0.10 * tint);
    c = (c - 0.5) * (1.0 + 0.6 * P[8].y) + 0.5;
    float l = max(dot(c, float3(0.299, 0.587, 0.114)), 1.0e-4);
    float lift = 0.25 * P[8].w * (1.0 - smoothstep(0.0, 0.5, l))
               + 0.25 * P[8].z * smoothstep(0.5, 1.0, l)
               + 0.15 * P[9].x * smoothstep(0.7, 1.0, l)
               + 0.10 * P[9].y * (1.0 - smoothstep(0.0, 0.25, l));
    c *= max(l + lift, 0.0) / l;
    float lum = dot(c, float3(0.299, 0.587, 0.114));
    float sat = max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
    c = lerp(float3(lum, lum, lum), c, 1.0 + P[10].x * (1.0 - clamp(sat, 0.0, 1.0)));
    c = lerp(float3(lum, lum, lum), c, 1.0 + P[10].y);
    c = colourMixer(c);
    return lerp(orig, c, keep);
}

)HLSL";

const char* kPostFxHlslMain = R"HLSL(
float4 PSMain(float4 position : SV_Position, float2 vUv : TEXCOORD0) : SV_Target {
#if PASS == 0
    // 0: bright pass, full size -> half size
    float3 c = box4(vUv);
    float l = dot(c, float3(0.299, 0.587, 0.114));
    return float4(c * smoothstep(P[1].y, P[1].y + 0.30, l), 1.0);
#elif PASS == 1
    // 1: separable 9-tap gaussian (linear sampling)
    float2 d = P[0].zw * P[0].xy;
    float3 c = uTex0.SampleLevel(uLinear, vUv, 0.0).rgb * 0.2270270270;
    c += uTex0.SampleLevel(uLinear, vUv + d * 1.3846153846, 0.0).rgb * 0.3162162162;
    c += uTex0.SampleLevel(uLinear, vUv - d * 1.3846153846, 0.0).rgb * 0.3162162162;
    c += uTex0.SampleLevel(uLinear, vUv + d * 3.2307692308, 0.0).rgb * 0.0702702703;
    c += uTex0.SampleLevel(uLinear, vUv - d * 3.2307692308, 0.0).rgb * 0.0702702703;
    return float4(c, 1.0);
#elif PASS == 2
    // 2: plain downsample
    return float4(box4(vUv), 1.0);
#elif PASS == 3
    // 3: ambient occlusion term
    float ao = clamp(ambientOcclusion(vUv, position.xy) * 2.0, 0.0, 1.0);
    return float4(ao, ao, ao, 1.0);
#elif PASS == 4
    // 4: depth-aware blur of the AO term
    float2 dd = P[0].zw * P[0].xy;
    float zc = linearDepth(uTex4.SampleLevel(uNearest, vUv, 0.0).r);
    float sumV = 0.0;
    float sumW = 0.0;
    for (int i = -4; i <= 4; i++) {
        float2 uvs = vUv + dd * float(i);
        float zs = linearDepth(uTex4.SampleLevel(uNearest, uvs, 0.0).r);
        float w = exp(-float(i * i) * 0.12) * exp(-abs(zs - zc) / (0.03 * zc + 1.0));
        sumV += uTex0.SampleLevel(uLinear, uvs, 0.0).r * w;
        sumW += w;
    }
    float ao = sumV / max(sumW, 0.0001);
    return float4(ao, ao, ao, 1.0);
#elif PASS == 5
    // 5: composite
    float3 src = uTex0.SampleLevel(uLinear, vUv, 0.0).rgb;
    float hud = 0.0;
    if (P[6].z > 0.5) {
        float3 d = abs(src - uTex3.SampleLevel(uLinear, vUv, 0.0).rgb);
        hud = step(0.012, max(d.r, max(d.g, d.b)));
    }
    float keep = 1.0 - hud;
    float radius = P[1].z;
    float3 bloom = (uTex1.SampleLevel(uLinear, vUv, 0.0).rgb * (0.6 + 0.45 * (1.0 - radius))
                + uTex2.SampleLevel(uLinear, vUv, 0.0).rgb * (0.9 * radius)) * P[1].x;
    bloom = min(bloom, float3(1.0, 1.0, 1.0)) * keep;
    float3 c = 1.0 - (1.0 - src) * (1.0 - bloom);
    // Sky: where the skybox still shows (compared with the frame taken right after it was
    // drawn) and, when depth is available, nothing solid was drawn. What the game drew over
    // the sky without depth (sun glare, stars, smoke, a water surface) is carried over as its
    // difference from the old sky; strong darkening is a solid object (leaves) and is kept.
    if (P[7].z > 0.5 && P[7].w > 0.0) {
        float3 sky = uTex6.SampleLevel(uLinear, vUv, 0.0).rgb;
        float3 delta = src - sky;
        float w;
        if (P[7].x > 0.5) {
            float darken = max(max(-delta.r, -delta.g), -delta.b);
            w = uTex4.SampleLevel(uNearest, vUv, 0.0).r >= 0.9999 ? 1.0 - smoothstep(0.12, 0.35, darken) : 0.0;
        } else {
            w = all(abs(delta) < 0.012) ? 1.0 : 0.0;
        }
        if (w > 0.0) {
            float3 newSky = clamp(drawSky(viewDirection(vUv)) + delta, 0.0, 1.0);
            newSky = 1.0 - (1.0 - newSky) * (1.0 - bloom);
            c = lerp(c, newSky, clamp(P[7].w, 0.0, 1.0) * keep * w);
        }
    }
    if (P[6].w > 0.5) {
        float ao = uTex5.SampleLevel(uLinear, vUv, 0.0).r * 0.5;
        c *= 1.0 - clamp(ao * P[2].x, 0.0, 0.85) * keep;
    }
    if (P[7].x > 0.5 && P[3].x > 0.0) {
        float d = uTex4.SampleLevel(uNearest, vUv, 0.0).r;
        if (d < 0.9999) {
            float dist = linearDepth(d);
            float amount = P[3].x * (1.0 - exp(-max(dist - P[3].z, 0.0) / P[3].y)) * keep;
            float3 tint = lerp(float3(0.36, 0.58, 1.00), float3(0.10, 0.12, 0.30), clamp(P[3].w, 0.0, 1.0));
            c = lerp(c, lerp(c * float3(0.80, 0.92, 1.22), tint, 0.5), amount);
        }
    }
    if (P[6].y > 0.5) {
        c = grade(c, vUv, hud);
    }
    if (P[7].y > 0.5) {
        c = adjust(clamp(c, 0.0, 1.0), hud);
    }
    return float4(clamp(c, 0.0, 1.0), 1.0);
#endif
}
)HLSL";

} // namespace

using Microsoft::WRL::ComPtr;

// Device objects for the screen effects, kept by the renderer.
struct PostFxD3D11 {
    struct Target {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11RenderTargetView> target;
        ComPtr<ID3D11ShaderResourceView> view;
    };

    bool initialized = false;
    bool failed = false;
    ComPtr<ID3DBlob> vertexBlob;
    ComPtr<ID3D11VertexShader> vertexShader;
    ComPtr<ID3D11PixelShader> pixelShaders[POSTFX_PASS_COUNT]; // compiled when first needed
    ComPtr<ID3D11Buffer> params;
    ComPtr<ID3D11SamplerState> samplers[2]; // linear, nearest
    ComPtr<ID3D11RasterizerState> rasterizer;
    ComPtr<ID3D11DepthStencilState> depthStencil;

    int width = 0, height = 0;
    Target targets[POSTFX_TEX_COUNT];
    // The menu is drawn before the game's frame, so for one frame after a resize it still uses the
    // old background.
    ComPtr<ID3D11ShaderResourceView> retiredMenuBackdrop;

    int depthWidth = 0, depthHeight = 0;
    ComPtr<ID3D11Texture2D> depth;
    ComPtr<ID3D11ShaderResourceView> depthView;
};

namespace {

bool CompileShader(pD3DCompile compile, const char* entry, const char* profile, int pass, ComPtr<ID3DBlob>& blob) {
    const std::string source = std::string(kPostFxHlslSky) + kPostFxHlslGrade + kPostFxHlslMain;
    const std::string passText = std::to_string(pass);
    const D3D_SHADER_MACRO macros[] = { { "PASS", passText.c_str() }, { nullptr, nullptr } };
    ComPtr<ID3DBlob> errors;
    const HRESULT hr = compile(source.c_str(), source.size(), nullptr, macros, nullptr, entry, profile,
                               D3DCOMPILE_OPTIMIZATION_LEVEL2, 0, blob.ReleaseAndGetAddressOf(), errors.GetAddressOf());
    if (FAILED(hr)) {
        SPDLOG_ERROR("[effects] {} (pass {}) failed to compile: {}", entry, pass,
                     errors ? (const char*)errors->GetBufferPointer() : "no details");
        return false;
    }
    return true;
}

bool InitEffects(ID3D11Device* device, pD3DCompile compile, PostFxD3D11& fx) {
    if (!CompileShader(compile, "VSMain", "vs_4_0", 0, fx.vertexBlob) ||
        FAILED(device->CreateVertexShader(fx.vertexBlob->GetBufferPointer(), fx.vertexBlob->GetBufferSize(), nullptr,
                                          fx.vertexShader.GetAddressOf()))) {
        return false;
    }

    D3D11_BUFFER_DESC bufferDesc = {};
    bufferDesc.ByteWidth = kPostFxParams * 4 * sizeof(float);
    bufferDesc.Usage = D3D11_USAGE_DYNAMIC;
    bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bufferDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device->CreateBuffer(&bufferDesc, nullptr, fx.params.GetAddressOf()))) {
        return false;
    }

    const D3D11_FILTER filters[2] = { D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_FILTER_MIN_MAG_MIP_POINT };
    for (int i = 0; i < 2; i++) {
        D3D11_SAMPLER_DESC samplerDesc = {};
        samplerDesc.Filter = filters[i];
        samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
        samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(device->CreateSamplerState(&samplerDesc, fx.samplers[i].GetAddressOf()))) {
            return false;
        }
    }

    D3D11_RASTERIZER_DESC rasterizerDesc = {};
    rasterizerDesc.FillMode = D3D11_FILL_SOLID;
    rasterizerDesc.CullMode = D3D11_CULL_NONE;
    rasterizerDesc.DepthClipEnable = true;
    if (FAILED(device->CreateRasterizerState(&rasterizerDesc, fx.rasterizer.GetAddressOf()))) {
        return false;
    }

    D3D11_DEPTH_STENCIL_DESC depthDesc = {};
    depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    depthDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
    return SUCCEEDED(device->CreateDepthStencilState(&depthDesc, fx.depthStencil.GetAddressOf()));
}

bool MakeTarget(ID3D11Device* device, PostFxD3D11::Target& out, int w, int h) {
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = w;
    desc.Height = h;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    out = {};
    return SUCCEEDED(device->CreateTexture2D(&desc, nullptr, out.texture.GetAddressOf())) &&
           SUCCEEDED(device->CreateRenderTargetView(out.texture.Get(), nullptr, out.target.GetAddressOf())) &&
           SUCCEEDED(device->CreateShaderResourceView(out.texture.Get(), nullptr, out.view.GetAddressOf()));
}

// Copies the game's depth buffer, so it can be read later and kept while the game is paused.
bool CopyDepth(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11ShaderResourceView* gameDepth,
               PostFxD3D11& fx, int w, int h) {
    ComPtr<ID3D11Resource> source;
    gameDepth->GetResource(source.GetAddressOf());
    if (fx.depthWidth != w || fx.depthHeight != h) {
        fx.depthWidth = fx.depthHeight = 0;
        fx.depthView.Reset();
        fx.depth.Reset();
        ComPtr<ID3D11Texture2D> sourceTexture;
        if (FAILED(source.As(&sourceTexture))) {
            return false;
        }
        // The same kind of texture as the game's, seen through the same kind of view.
        D3D11_TEXTURE2D_DESC desc;
        D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc;
        sourceTexture->GetDesc(&desc);
        gameDepth->GetDesc(&viewDesc);
        if (FAILED(device->CreateTexture2D(&desc, nullptr, fx.depth.GetAddressOf())) ||
            FAILED(device->CreateShaderResourceView(fx.depth.Get(), &viewDesc, fx.depthView.GetAddressOf()))) {
            return false;
        }
        fx.depthWidth = w;
        fx.depthHeight = h;
    }
    context->CopyResource(fx.depth.Get(), source.Get());
    return true;
}

} // namespace

void* GfxRenderingAPIDX11::PostProcess(int fbId, const PostFxSettings& s) {
    const FramebufferDX11& fb = mFrameBuffers[fbId];
    const TextureData& source = mTextures[fb.texture_id];
    const int w = (int)source.width, h = (int)source.height;
    const bool effects = s.runEffects && s.Any();
    if (!mPostFx) {
        mPostFx = std::make_shared<PostFxD3D11>();
    }
    PostFxD3D11& fx = *mPostFx;
    fx.retiredMenuBackdrop.Reset();
    if (!source.resource_view || w < 16 || h < 16 || fx.failed || (!effects && !s.menuBlur)) {
        return GetFramebufferTextureId(fbId);
    }
    auto giveUp = [&]() {
        fx.failed = true;
        // Still on screen this frame if the menu is open.
        if (!fx.retiredMenuBackdrop) {
            fx.retiredMenuBackdrop = fx.targets[POSTFX_MENU_SMOOTH].view;
        }
        GetPostFxSettings().menuBackdrop = 0;
        SPDLOG_ERROR("[effects] screen effects disabled: setup failed");
        return GetFramebufferTextureId(fbId);
    };
    if (!fx.initialized) {
        fx.initialized = true;
        if (!InitEffects(mDevice.Get(), mD3dCompile, fx)) {
            return giveUp();
        }
    }
    if (fx.width != w || fx.height != h) {
        fx.retiredMenuBackdrop = fx.targets[POSTFX_MENU_SMOOTH].view;
        for (int i = kPostFxFirstTarget; i < POSTFX_TEX_COUNT; i++) {
            int tw, th;
            PostFxTexSize(i, w, h, tw, th);
            if (!MakeTarget(mDevice.Get(), fx.targets[i], tw, th)) {
                return giveUp();
            }
        }
        fx.width = w;
        fx.height = h;
    }

    auto snapshotOf = [&](int id) -> ID3D11ShaderResourceView* {
        if (id < 0 || (size_t)id >= mFrameBuffers.size()) {
            return nullptr;
        }
        const TextureData& snap = mTextures[mFrameBuffers[id].texture_id];
        return snap.width == source.width && snap.height == source.height ? snap.resource_view.Get() : nullptr;
    };

    // Depth (for AO, haze and finding the sky). Multisampled depth can't be read this way, so those
    // effects are skipped with MSAA.
    bool hasDepth = false;
    const bool wantDepth = effects && PostFxWantsDepth(s);
    if (wantDepth && s.freezeDepth) {
        hasDepth = fx.depthView && fx.depthWidth == w && fx.depthHeight == h;
    } else if (wantDepth && fb.depth_stencil_srv && fb.msaa_level <= 1) {
        hasDepth = CopyDepth(mDevice.Get(), mContext.Get(), fb.depth_stencil_srv.Get(), fx, w, h);
    }

    ID3D11ShaderResourceView* views[POSTFX_TEX_COUNT];
    for (int i = 0; i < POSTFX_TEX_COUNT; i++) {
        views[i] = fx.targets[i].view.Get();
    }
    views[POSTFX_SOURCE] = source.resource_view.Get();
    views[POSTFX_HUD_SNAPSHOT] = snapshotOf(s.hudSnapshotFb);
    views[POSTFX_SKY_SNAPSHOT] = s.modernSky ? snapshotOf(s.skySnapshotFb) : nullptr;
    views[POSTFX_DEPTH] = hasDepth ? fx.depthView.Get() : nullptr;

    D3D11_VIEWPORT previousViewport = {};
    UINT viewportCount = 1;
    mContext->RSGetViewports(&viewportCount, &previousViewport);

    mContext->IASetInputLayout(nullptr);
    mContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    mContext->VSSetShader(fx.vertexShader.Get(), nullptr, 0);
    mContext->RSSetState(fx.rasterizer.Get());
    mContext->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    mContext->OMSetDepthStencilState(fx.depthStencil.Get(), 0);
    ID3D11SamplerState* samplers[2] = { fx.samplers[0].Get(), fx.samplers[1].Get() };
    mContext->PSSetSamplers(0, 2, samplers);
    // Slot 3: the game's own shaders use 0 to 2.
    mContext->PSSetConstantBuffers(3, 1, fx.params.GetAddressOf());

    ID3D11ShaderResourceView* const noInputs[kPostFxInputs] = {};
    bool ok = true;
    const PostFxFrame frame = { w,
                                h,
                                effects,
                                views[POSTFX_HUD_SNAPSHOT] != nullptr,
                                views[POSTFX_SKY_SNAPSHOT] != nullptr,
                                hasDepth };
    RunPostFxPasses(s, frame, [&](const PostFxPass& pass, const float(&params)[kPostFxParams][4]) {
        if (!ok) {
            return;
        }
        ComPtr<ID3D11PixelShader>& shader = fx.pixelShaders[pass.type];
        if (!shader) {
            ComPtr<ID3DBlob> blob;
            if (!CompileShader(mD3dCompile, "PSMain", "ps_4_0", pass.type, blob) ||
                FAILED(mDevice->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr,
                                                  shader.GetAddressOf()))) {
                ok = false;
                return;
            }
        }
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (FAILED(mContext->Map(fx.params.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            ok = false;
            return;
        }
        memcpy(mapped.pData, params, sizeof(params));
        mContext->Unmap(fx.params.Get(), 0);

        // A texture can't be read and drawn to at once, so let go of the last pass's inputs first.
        mContext->PSSetShaderResources(0, kPostFxInputs, noInputs);
        mContext->OMSetRenderTargets(1, fx.targets[pass.target].target.GetAddressOf(), nullptr);
        ID3D11ShaderResourceView* inputs[kPostFxInputs];
        for (int i = 0; i < kPostFxInputs; i++) {
            inputs[i] = views[pass.inputs[i]];
        }
        mContext->PSSetShaderResources(0, kPostFxInputs, inputs);
        const D3D11_VIEWPORT viewport = { 0.0f, 0.0f, (float)pass.width, (float)pass.height, 0.0f, 1.0f };
        mContext->RSSetViewports(1, &viewport);
        mContext->PSSetShader(shader.Get(), nullptr, 0);
        mContext->Draw(3, 0);
    });

    // Back to what the game's renderer had, and have it set again whatever it remembers as set.
    mContext->PSSetShaderResources(0, kPostFxInputs, noInputs);
    const FramebufferDX11& current = mFrameBuffers[mCurrentFramebuffer];
    mContext->OMSetRenderTargets(1, current.render_target_view.GetAddressOf(),
                                 current.has_depth_buffer ? current.depth_stencil_view.Get() : nullptr);
    if (viewportCount > 0) {
        mContext->RSSetViewports(1, &previousViewport);
    }
    mContext->RSSetState(mRasterizerState.Get());
    mContext->OMSetDepthStencilState(mDepthStencilState.Get(), 0);
    mLastPrimitaveTopology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    mLastShaderProgram = nullptr;
    mLastBlendState = nullptr;
    for (int i = 0; i < SHADER_MAX_TEXTURES; i++) {
        mLastResourceViews[i] = nullptr;
        mLastSamplerStates[i] = nullptr;
    }

    if (!ok) {
        return giveUp();
    }
    if (s.menuBlur) {
        GetPostFxSettings().menuBackdrop = (uintptr_t)views[POSTFX_MENU_SMOOTH];
    }
    return effects ? (void*)views[POSTFX_OUT] : GetFramebufferTextureId(fbId);
}

} // namespace Fast

#endif
