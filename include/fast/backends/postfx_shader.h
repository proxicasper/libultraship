#pragma once

// The Artist Hub screen effects shader: one source for every rendering backend. It is written in
// the part that GLSL, HLSL and Metal's language have in common; each backend puts a short prelude in
// front that defines the differences:
//   float2..4, lerp, frac, atan2, saturate   as in HLSL
//   P                    the parameters (float4[26], listed in postfx_passes.h)
//   TEX(uTexN, uv)       texture N (0 to 3, 5 to 7) at uv, linear filtering, edges clamped
//   DEPTH(uv)            the depth (texture 4) at uv as a float, no filtering
//   PASS                 the pass to run (PostFxPassType)
//   FX_LOOP, FX_BRANCH   hints in front of a loop or an if; may be empty
// and calls postFxMain.
//
// In parts because Microsoft's compiler limits how long one string can be (16380 bytes).

namespace Fast {

inline const char* const kPostFxShaderSky = R"FX(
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
    return c.z * lerp(K.xxx, saturate(p - K.xxx), c.y);
}

float linearDepth(float d) {
    float zNear = P[2].z, zFar = P[2].w;
    return zNear * zFar / (zFar - saturate(d) * (zFar - zNear));
}

float3 box4(float2 uv) {
    float2 t = P[0].xy;
    float3 c = TEX(uTex0, uv + t * float2(-0.5, -0.5)).rgb;
    c += TEX(uTex0, uv + t * float2(0.5, -0.5)).rgb;
    c += TEX(uTex0, uv + t * float2(-0.5, 0.5)).rgb;
    c += TEX(uTex0, uv + t * float2(0.5, 0.5)).rgb;
    return c * 0.25;
}

// Horizon-style ambient occlusion from the depth buffer, in inverse-depth space so
// silhouettes don't darken the background behind them.
float ambientOcclusion(float2 uv, float2 fragCoord) {
    float d0 = DEPTH(uv);
    if (d0 >= 0.9999) {
        return 0.0;
    }
    float radius = P[2].y;
    float z0 = linearDepth(d0);
    float2 px = P[0].xy;
    float rpx = clamp(radius * 0.866 / (px.y * z0), 2.0, 40.0);
    float a0 = 6.2831853 * frac(52.9829189 * frac(dot(fragCoord, float2(0.06711056, 0.00583715))));
    float iz0 = 1.0 / z0;
    float izR = 1.0 / linearDepth(DEPTH(uv + float2(px.x, 0.0)));
    float izL = 1.0 / linearDepth(DEPTH(uv - float2(px.x, 0.0)));
    float izU = 1.0 / linearDepth(DEPTH(uv + float2(0.0, px.y)));
    float izD = 1.0 / linearDepth(DEPTH(uv - float2(0.0, px.y)));
    float gx = (abs(izR - iz0) < abs(iz0 - izL)) ? (izR - iz0) : (iz0 - izL);
    float gy = (abs(izU - iz0) < abs(iz0 - izD)) ? (izU - iz0) : (iz0 - izD);
    float occ = 0.0;
    for (int i = 0; i < 12; i++) {
        float t = (float(i) + 0.5) / 12.0;
        float a = a0 + float(i) * 2.39996323;
        float2 off = float2(cos(a), sin(a)) * (rpx * sqrt(t));
        float izP = max(iz0 + gx * off.x + gy * off.y, 1.0e-6);
        float iz1 = 1.0 / linearDepth(DEPTH(uv + off * px));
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
    FX_LOOP for (int i = 0; i < 8; i++) {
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

// How thick the clouds are in a direction, 0..1. They drift with time.
float2 cloudPlace(float3 d) {
    return d.xz / (d.y + 0.08) * 1.2 + float2(0.020, 0.008) * P[12].w;
}

float cloudDensity(float3 d) {
    float cover = P[13].w;
    if (cover <= 0.001 || d.y <= 0.0) {
        return 0.0;
    }
    return smoothstep(1.0 - cover, 1.25 - cover, fbm(cloudPlace(d))) * smoothstep(0.0, 0.12, d.y);
}

float3 drawSky(float3 d) {
    float e = saturate(d.y);
    float3 col = lerp(P[12].rgb, P[11].rgb, pow(e, 0.6));
    // Stars at night, fewer and fainter toward the horizon.
    float starsVis = P[16].w * smoothstep(0.0, 0.30, d.y);
    FX_BRANCH if (starsVis > 0.0) {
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
        const float radius = 0.07;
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
        col = 1.0 - (1.0 - col) * (1.0 - saturate(glowC * sunGlow * sunVis));
        sunDisk = (1.0 - smoothstep(radius * 0.4, radius, ang)) * sunVis;
        col = lerp(col, float3(1.0, 1.0, 1.0), sunDisk);
        // The diffuse light that comes through cloud: a soft patch without the rays.
        sunGlow = (0.9 * exp(-ang / 0.12) + 0.35 * exp(-ang / 0.30)) * sunVis;
    }
    float dens = cloudDensity(d);
    if (dens > 0.0) {
        float shade = 0.80 + 0.20 * smoothstep(0.35, 0.85, fbm(cloudPlace(d) * 1.7 + 3.1));
        float3 cloud = P[16].rgb * shade;
        // Clouds in front of the sun light up: its glow shows through as a bright patch and the
        // disk stays faintly visible, dimmer the thicker the cloud.
        cloud = 1.0 - (1.0 - cloud) * (1.0 - saturate(glowC * sunGlow * 0.55));
        cloud = lerp(cloud, float3(1.0, 1.0, 1.0), sunDisk * 0.35);
        col = lerp(col, cloud, dens * 0.9);
    }
    return col;
}


)FX";

inline const char* const kPostFxShaderGrade = R"FX(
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
    float3 hsv = rgb2hsv(saturate(c));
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

// Where each band sits on the hue circle, in degrees (8 is red again).
float mixerCentre(int i) {
    if (i < 3) {
        return 30.0 * float(i);
    }
    if (i < 6) {
        return 60.0 * float(i - 1);
    }
    return i < 8 ? 30.0 * float(i + 3) : 360.0;
}

// Lightroom-style colour mixer. Each pixel's hue falls between two of the 8 band centres
// (red 0, orange 30, yellow 60, green 120, aqua 180, blue 240, purple 270, magenta 300 degrees)
// and takes their settings blended by how close it is. Greys are left alone.
float3 colourMixer(float3 c) {
    float3 hsv = rgb2hsv(max(c, float3(0.0, 0.0, 0.0)));
    float h = hsv.x * 360.0;
    int i = 0;
    for (int k = 0; k < 8; k++) {
        if (h >= mixerCentre(k)) {
            i = k;
        }
    }
    int j = i == 7 ? 0 : i + 1;
    float span = mixerCentre(i + 1) - mixerCentre(i);
    float t = smoothstep(0.0, 1.0, (h - mixerCentre(i)) / span);
    float hueAmt = lerp(mixerBand(18, i), mixerBand(18, j), t);
    float satAmt = lerp(mixerBand(20, i), mixerBand(20, j), t);
    float lumAmt = lerp(mixerBand(22, i), mixerBand(22, j), t);
    // Colourful pixels get the full change; near-greys barely any.
    float colourful = smoothstep(0.02, 0.25, hsv.y);
    // Hue: up to half the way to the neighbouring band (about 15-30 degrees).
    hsv.x = frac(hsv.x + hueAmt * 0.5 * span / 360.0 * colourful + 1.0);
    hsv.y = saturate(hsv.y * (1.0 + satAmt * colourful));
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
    c = lerp(float3(lum, lum, lum), c, 1.0 + P[10].x * (1.0 - saturate(sat)));
    c = lerp(float3(lum, lum, lum), c, 1.0 + P[10].y);
    c = colourMixer(c);
    return lerp(orig, c, keep);
}


)FX";

inline const char* const kPostFxShaderMain = R"FX(
// How much of the sky still shows at uv, where the picture is now `src`, compared with the frame taken right
// after the sky was drawn. Glare, smoke and stars in front of it let light through; strong darkening is a
// solid object without depth (leaves).
float skyShows(float2 uv, float3 src) {
    float3 delta = src - TEX(uTex6, uv).rgb;
    float darken = max(max(-delta.r, -delta.g), -delta.b);
    if (P[7].x > 0.5) {
        return DEPTH(uv) >= 0.9999 ? 1.0 - smoothstep(0.12, 0.35, darken) : 0.0;
    }
    // Without depth (MSAA) anything darker than the sky counts as solid.
    return 1.0 - smoothstep(0.012, 0.06, darken);
}

// Godlight on one pixel: the smeared open sky, in the colour of the sun, strongest around it.
// Distant things get more of it, since there is more lit air in front of them.
float3 godlight(float2 uv, float2 fragCoord) {
    float3 sd = normalize(P[17].xyz);
    float ang = acos(clamp(dot(viewDirection(uv), sd), -1.0, 1.0));
    float light = TEX(uTex7, uv).r;
    float reach = P[24].w / 0.6;
    light = light * sqrt(light) * (1.70 * exp(-ang / (0.35 * reach)) + 1.50 * exp(-ang / reach));
    if (P[7].x > 0.5) {
        float d = DEPTH(uv);
        light *= d < 0.9999 ? 0.45 + 0.55 * (1.0 - exp(-linearDepth(d) / 900.0)) : 0.30;
    }
    float low = 1.0 - smoothstep(0.10, 0.85, sd.y);
    float3 colour = lerp(float3(1.00, 0.95, 0.82), float3(1.00, 0.70, 0.36), low);
    // A little noise, so the long soft fades show no steps.
    float noise = frac(52.9829189 * frac(dot(fragCoord, float2(0.06711056, 0.00583715)))) - 0.5;
    return saturate(colour * (light * P[24].z) + noise / 255.0);
}

// vUv runs from (0, 0) at the first row of the texture (the top of the screen); fragCoord is in pixels.
float4 postFxMain(float2 vUv, float2 fragCoord) {
    if (PASS == 0) {
        // 0: bright pass, full size -> half size
        float3 c = box4(vUv);
        float l = dot(c, float3(0.299, 0.587, 0.114));
        return float4(c * smoothstep(P[1].y, P[1].y + 0.30, l), 1.0);
    }
    if (PASS == 1) {
        // 1: separable 9-tap gaussian (linear sampling)
        float2 d = P[0].zw * P[0].xy;
        float3 c = TEX(uTex0, vUv).rgb * 0.2270270270;
        c += TEX(uTex0, vUv + d * 1.3846153846).rgb * 0.3162162162;
        c += TEX(uTex0, vUv - d * 1.3846153846).rgb * 0.3162162162;
        c += TEX(uTex0, vUv + d * 3.2307692308).rgb * 0.0702702703;
        c += TEX(uTex0, vUv - d * 3.2307692308).rgb * 0.0702702703;
        return float4(c, 1.0);
    }
    if (PASS == 2) {
        // 2: plain downsample
        return float4(box4(vUv), 1.0);
    }
    if (PASS == 3) {
        // 3: ambient occlusion term
        float ao = saturate(ambientOcclusion(vUv, fragCoord) * 2.0);
        return float4(ao, ao, ao, 1.0);
    }
    if (PASS == 4) {
        // 4: depth-aware blur of the AO term
        float2 dd = P[0].zw * P[0].xy;
        float zc = linearDepth(DEPTH(vUv));
        float sumV = 0.0;
        float sumW = 0.0;
        for (int i = -4; i <= 4; i++) {
            float2 uvs = vUv + dd * float(i);
            float zs = linearDepth(DEPTH(uvs));
            float w = exp(-float(i * i) * 0.12) * exp(-abs(zs - zc) / (0.03 * zc + 1.0));
            sumV += TEX(uTex0, uvs).r * w;
            sumW += w;
        }
        float ao = sumV / max(sumW, 0.0001);
        return float4(ao, ao, ao, 1.0);
    }
    if (PASS == 5) {
        // 5: godlight, where the sky is open (clouds of the modern sky let half the light through)
        float open = skyShows(vUv, TEX(uTex0, vUv).rgb);
        float3 view = viewDirection(vUv);
        FX_BRANCH if (open > 0.0 && P[7].w > 0.0) {
            open *= 1.0 - 0.5 * cloudDensity(view);
        }
        // Mostly the sky around the sun, so the gaps next to it throw distinct beams.
        float ang = acos(clamp(dot(view, normalize(P[17].xyz)), -1.0, 1.0));
        open *= 0.25 + 0.75 * exp(-ang * ang / 0.12);
        return float4(open, open, open, 1.0);
    }
    if (PASS == 6) {
        // 6: godlight, smeared away from the sun: the average of 8 steps toward it
        float2 toSun = P[24].xy - vUv;
        float dist = length(toSun * float2(P[25].x, 1.0));
        float2 stepUv = toSun * (min(1.0, P[24].w / max(dist, 0.0001)) * P[25].y / 8.0);
        float sum = 0.0;
        for (int i = 0; i < 8; i++) {
            sum += TEX(uTex0, vUv + stepUv * float(i)).r;
        }
        sum /= 8.0;
        return float4(sum, sum, sum, 1.0);
    }
    if (PASS == 7) {
        // 7: the modern sky
        return float4(saturate(drawSky(viewDirection(vUv))), 1.0);
    }
    // 8: composite
    float3 src = TEX(uTex0, vUv).rgb;
    float hud = 0.0;
    if (P[6].z > 0.5) {
        float3 d = abs(src - TEX(uTex3, vUv).rgb);
        // Soft, so the faint edges and shadows of the HUD don't keep a dark rim of unlit world.
        hud = smoothstep(0.004, 0.12, max(d.r, max(d.g, d.b)));
    }
    float keep = 1.0 - hud;
    float radius = P[1].z;
    float3 bloom = (TEX(uTex1, vUv).rgb * (0.6 + 0.45 * (1.0 - radius))
                + TEX(uTex2, vUv).rgb * (0.9 * radius)) * P[1].x;
    bloom = min(bloom, float3(1.0, 1.0, 1.0)) * keep;
    float3 c = 1.0 - (1.0 - src) * (1.0 - bloom);
    if (P[6].w > 0.5) {
        float ao = TEX(uTex5, vUv).r * 0.5;
        c *= 1.0 - clamp(ao * P[2].x, 0.0, 0.85) * keep;
    }
    if (P[7].x > 0.5 && P[3].x > 0.0) {
        float d = DEPTH(vUv);
        if (d < 0.9999) {
            float dist = linearDepth(d);
            float amount = P[3].x * (1.0 - exp(-max(dist - P[3].z, 0.0) / P[3].y)) * keep;
            float3 tint = lerp(float3(0.36, 0.58, 1.00), float3(0.10, 0.12, 0.30), saturate(P[3].w));
            c = lerp(c, lerp(c * float3(0.80, 0.92, 1.22), tint, 0.5), amount);
        }
    }
    if (P[24].z > 0.0) {
        c = 1.0 - (1.0 - saturate(c)) * (1.0 - godlight(vUv, fragCoord) * keep);
    }
    if (P[6].y > 0.5) {
        c = grade(c, vUv, hud);
    }
    if (P[7].y > 0.5) {
        c = adjust(saturate(c), hud);
    }
    return float4(saturate(c), 1.0);
}
)FX";

} // namespace Fast
