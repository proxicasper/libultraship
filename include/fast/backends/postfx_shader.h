#pragma once

// The Artist Hub screen effects shader: one source for every rendering backend. It is written in
// the part that GLSL, HLSL and Metal's language have in common; each backend puts a short prelude in
// front that defines the differences:
//   float2..4, lerp, frac, atan2, saturate   as in HLSL
//   P                    the parameters (float4[40], listed in postfx_passes.h)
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

// Where a pixel is in the world, from how far away it is.
float3 worldAt(float2 uv) {
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    return P[30].xyz + (P[13].xyz + ndc.x * P[14].xyz + ndc.y * P[15].xyz) * linearDepth(DEPTH(uv));
}

// One pixel of the shadow map, counted from its first. 1 when the light reaches as deep as `depth` there.
float shadowTap(float2 cell, float depth) {
    return step(depth, TEX(uTex0, (cell + 0.5) / float2(6144.0, 2048.0)).r);
}

// Where a world position is in the shadow map: pixel in the map, depth, and 1 for the coarse map (2 outside both).
float4 shadowPlace(float3 pos) {
    float4 p = float4(pos, 1.0);
    float3 m = float3(dot(P[26], p), dot(P[27], p), dot(P[28], p));
    float2 edge = abs(m.xy - 0.5);
    if (max(edge.x, edge.y) < 0.49) {
        return float4(m.xy * 2048.0, m.z, 0.0);
    }
    m.xy = m.xy * P[29].x + P[29].yz;
    edge = abs(m.xy - 0.5);
    return float4(m.xy * 2048.0, m.z, max(edge.x, edge.y) < 0.49 ? 1.0 : 2.0);
}

// How much of the light reaches a place in the shadow map (as from shadowPlace, or 2 for the lamp's map), with a soft
// edge a few pixels wide.
float lightReaching(float4 place) {
    float2 cell = floor(place.xy - 0.5);
    float2 f = place.xy - 0.5 - cell;
    cell.x += place.w * 2048.0;
    float sum = 0.0;
    FX_LOOP for (int y = -1; y <= 2; y++) {
        for (int x = -1; x <= 2; x++) {
            float wx = x == -1 ? 1.0 - f.x : (x == 2 ? f.x : 1.0);
            float wy = y == -1 ? 1.0 - f.y : (y == 2 ? f.y : 1.0);
            sum += wx * wy * shadowTap(cell + float2(float(x), float(y)), place.z);
        }
    }
    return sum / 9.0;
}

// The same as shadowTint, for the shadows a lamp casts.
float3 lampTint(float3 pos, float3 n) {
    float3 toLamp = P[37].xyz - pos;
    float dist = length(toLamp);
    float strength = saturate(1.0 - dist * dist / (P[37].w * P[37].w)) * P[38].w;
    strength *= smoothstep(0.0, 0.2, dot(n, toLamp) / max(dist, 1.0));
    FX_BRANCH if (strength <= 0.001) {
        return float3(1.0, 1.0, 1.0);
    }
    float4 p = float4(pos + n * 1.5 + toLamp / max(dist, 1.0) * 1.5, 1.0);
    float ahead = dot(P[36], p);
    float2 uv = float2(dot(P[34], p), dot(P[35], p)) / max(ahead, 1.0);
    float2 edge = abs(uv - 0.5);
    if (ahead < 6.0 || max(edge.x, edge.y) > 0.49) {
        return float3(1.0, 1.0, 1.0);
    }
    float shade = 1.0 - lightReaching(float4(uv * 2048.0, ahead / P[37].w, 2.0));
    float3 other = P[33].rgb + P[32].rgb * 0.5;
    return lerp(float3(1.0, 1.0, 1.0), other / max(other + P[38].rgb, float3(0.001, 0.001, 0.001)), shade * strength);
}

// The step to the next pixel of the same surface, right or left (or down or up): the side that carries on in a straight
// line, so a surface keeps its direction right up to where another one meets it.
float3 surfaceStep(float2 uv, float3 pos, float depth, float2 px) {
    float ahead = abs(2.0 * DEPTH(uv + px) - DEPTH(uv + 2.0 * px) - depth);
    float behind = abs(2.0 * DEPTH(uv - px) - DEPTH(uv - 2.0 * px) - depth);
    return ahead < behind ? worldAt(uv + px) - pos : pos - worldAt(uv - px);
}

// How far a pixel is from carrying on what's beside it, right and left (or down and up), in pixels: 0 on a flat surface
// from any angle, a lot in a gap between two blades of grass or on their edges, where surfaceStep has little to go by.
float standsApart(float2 uv, float2 px) {
    float here = DEPTH(uv);
    float bend = DEPTH(uv + px) + DEPTH(uv - px) - 2.0 * here; // depths as stored run straight along a flat surface
    float dist = linearDepth(here);
    return abs(linearDepth(here - bend) - dist) / max(dist * P[0].y, 0.001);
}

// The colour of light this bright: all other light, with as much of the main light as that takes. Light stops at full,
// each colour by itself, as it did on the surface: an evening sun has more red than fits.
float3 lightColour(float level, float without) {
    float3 c = saturate(P[33].rgb + P[32].rgb * saturate((level - without) / max(1.0 - without, 0.001)));
    return c * (level / max(dot(c, float3(0.299, 0.587, 0.114)), 0.001));
}

// What to multiply the picture with: 1 in the light; in a shadow, what is left without the main light. Surfaces say
// how brightly they are lit (see tellLight in Shading.h), so a shadow has the same tone wherever it falls, with no
// second, shaded side on what is in it.
float3 shadowTint(float2 uv) {
    float d = DEPTH(uv);
    float told = TEX(uTex1, uv).a;
    if (d >= 0.9999 || told < 0.002) {
        return float3(1.0, 1.0, 1.0);
    }
    float3 pos = worldAt(uv);
    float2 px = P[0].xy;
    float3 n = cross(surfaceStep(uv, pos, d, float2(px.x, 0.0)), surfaceStep(uv, pos, d, float2(0.0, px.y)));
    n = n / max(length(n), 1.0e-6);
    float3 toEye = P[30].xyz - pos;
    if (dot(n, toEye) < 0.0) {
        n = -n;
    }
    float3 tint = lampTint(pos, n);
    float facing = dot(n, P[31].xyz);
    bool known = told < 0.998;
    // What doesn't say how it is lit was painted dark where it faces away from the light.
    float lightHere = smoothstep(0.0, 0.25, facing);
    FX_BRANCH if ((lightHere <= 0.0 && !known) || P[30].w * P[31].w <= 0.0) {
        return tint;
    }
    float coarse = shadowPlace(pos).w;
    float texel = P[29].w * (coarse > 0.5 ? 1.0 / P[29].x : 1.0);
    // Off the surface, further at a grazing angle, so it doesn't shade itself. Not toward the light: beside a wall that
    // would be past the wall, and a bright line would run along its foot.
    float slant = saturate(facing);
    float3 from = pos + n * texel * (0.6 + 2.9 * sqrt(1.0 - slant * slant));
    if (known) {
        // In a gap a pixel wide the direction above is a guess, which can lead into the ground and make a black speck.
        // Toward the eye instead, and a little up: that way is always open, as the pixel can be seen.
        float3 open = normalize(toEye / max(length(toEye), 1.0) + float3(0.0, 0.5, 0.0));
        float apart = max(standsApart(uv, float2(px.x, 0.0)), standsApart(uv, float2(0.0, px.y)));
        from = lerp(from, pos + open * texel * 4.0, smoothstep(0.3, 1.0, apart));
        // Where its triangles turn away from the light a model would shade itself in flat patches: start further out.
        // Not where the light still falls on them, however low: the foot of a wall would be lit through it.
        // After the above, or the edges between those triangles would show as dark lines.
        from += P[31].xyz * (30.0 * (1.0 - smoothstep(0.0, 0.06, facing)));
    }
    float4 place = shadowPlace(from);
    float shade = place.w > 1.5 ? 0.0 : 1.0 - lightReaching(place);
    shade *= 1.0 - smoothstep(3500.0, 6000.0, length(toEye)); // fades before the map ends
    if (!known) {
        shade *= lightHere;
    }
    // Brightness counts from 1: fully in the main light.
    float3 weights = float3(0.299, 0.587, 0.114);
    float without = dot(P[33].rgb, weights) / max(dot(saturate(P[33].rgb + P[32].rgb), weights), 0.001);
    float tone = lerp(1.0, max(without, 0.4) * P[33].w, P[30].w);
    float now = known ? told * told * (2.0 * 255.0 * 255.0 / (254.0 * 254.0)) : 1.0;
    // Shading is never darker than a shadow, or an edge would show where one turns into the other.
    float wanted = lerp(now, lerp(max(now, tone), tone, shade), P[31].w);
    return tint * min(lightColour(wanted, without) / max(lightColour(now, without), float3(0.001, 0.001, 0.001)), 4.0);
}
)FX"
    // In two pieces: Windows allows about 16000 characters in one.
    R"FX(
// How much of the way to a pixel lies in the light, 0..1; further away counts for more air.
float lightInAir(float2 uv, float2 fragCoord) {
    float3 toPixel = worldAt(uv) - P[30].xyz;
    float dist = max(length(toPixel), 1.0);
    float3 dir = toPixel / dist;
    float reach = min(dist, 3200.0);
    float start = frac(52.9829189 * frac(dot(fragCoord, float2(0.06711056, 0.00583715))));
    float sum = 0.0;
    FX_LOOP for (int i = 0; i < 32; i++) {
        float t = (float(i) + start) / 32.0;
        float3 pos = P[30].xyz + dir * (reach * t);
        float4 place = shadowPlace(pos);
        float lit = 1.0;
        if (place.w < 1.5) {
            lit = shadowTap(float2(floor(place.x) + place.w * 2048.0, floor(place.y)), place.z);
        }
        sum += lit;
    }
    return sum / 32.0 * (1.0 - exp(-reach / 900.0));
}

// How far a point this far away spreads, in pixels.
float blurCircle(float dist) {
    return min(max(abs(dist - P[39].x) - P[39].y, 0.0) / max(dist, 1.0) * P[39].z, P[39].w);
}

// Depth of field: the average of everything around that spreads as far as here. The picture's alpha says how much of a
// pixel is the world (1) and how much is drawn over it (0: the HUD, black bars), which stays sharp and doesn't spread.
float4 depthOfField(float2 uv) {
    float here = linearDepth(DEPTH(uv));
    float scale = P[0].w;
    float hereSize = blurCircle(here) * scale;
    float most = P[39].w * scale;
    float4 mine = TEX(uTex0, uv);
    float3 sum = mine.rgb * mine.rgb; // squared, about linear light, so bright spots stay bright
    float total = 1.0;
    int count = int(P[0].z + 0.5);
    FX_LOOP for (int i = 0; i < count; i++) {
        float r = most * sqrt((float(i) + 0.5) / float(count));
        float a = float(i) * 2.39996323;
        float2 at = uv + float2(cos(a), sin(a)) * r * P[0].xy;
        float4 c = TEX(uTex0, at);
        float there = linearDepth(DEPTH(at));
        float size = blurCircle(there) * scale;
        // What's further away can't spread over something sharp in front of it.
        if (there > here) {
            size = min(size, hereSize * 2.0);
        }
        sum += lerp(sum / total, c.rgb * c.rgb, smoothstep(r - 0.5, r + 0.5, size) * c.a);
        total += 1.0;
    }
    bool more = P[0].w >= 1.0; // the second, smaller disc still needs to know; after it the picture is whole
    return float4(lerp(mine.rgb, sqrt(sum / total), mine.a), more ? mine.a : 1.0);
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
    if (PASS == 8) {
        // 8: the game's picture with the shadows of the main light
        return float4(TEX(uTex1, vUv).rgb * shadowTint(vUv), 1.0);
    }
    if (PASS == 9) {
        // 9: light in the air
        float air = lightInAir(vUv, fragCoord);
        return float4(air, air, air, 1.0);
    }
    if (PASS == 11) {
        // 11: depth of field
        return depthOfField(vUv);
    }
    if (PASS == 12) {
        // 12: wide blur, one step smaller
        float2 o = 0.5 * P[0].z * P[0].xy;
        float3 c = TEX(uTex0, vUv).rgb * 4.0;
        c += TEX(uTex0, vUv - o).rgb;
        c += TEX(uTex0, vUv + o).rgb;
        c += TEX(uTex0, vUv + float2(o.x, -o.y)).rgb;
        c += TEX(uTex0, vUv - float2(o.x, -o.y)).rgb;
        return float4(c / 8.0, 1.0);
    }
    if (PASS == 13) {
        // 13: wide blur, one step larger
        float2 o = 0.5 * P[0].z * P[0].xy;
        float3 c = TEX(uTex0, vUv + float2(-2.0 * o.x, 0.0)).rgb;
        c += TEX(uTex0, vUv + float2(2.0 * o.x, 0.0)).rgb;
        c += TEX(uTex0, vUv + float2(0.0, -2.0 * o.y)).rgb;
        c += TEX(uTex0, vUv + float2(0.0, 2.0 * o.y)).rgb;
        c += TEX(uTex0, vUv + float2(-o.x, o.y)).rgb * 2.0;
        c += TEX(uTex0, vUv + o).rgb * 2.0;
        c += TEX(uTex0, vUv + float2(o.x, -o.y)).rgb * 2.0;
        c += TEX(uTex0, vUv - o).rgb * 2.0;
        return float4(c / 12.0, 1.0);
    }
    // 10: composite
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
    if (P[31].w > 0.0) {
        // Air lit by the sun or moon, brightest toward it.
        float toward = dot(viewDirection(vUv), P[31].xyz);
        float air = TEX(uTex6, vUv).r * (0.08 + 0.72 * pow(saturate(0.5 + 0.5 * toward), 5.0));
        // The open sky is bright enough already.
        air *= DEPTH(vUv) < 0.9999 ? 1.0 : 0.4;
        float3 tint = P[32].rgb / max(max(P[32].r, P[32].g), max(P[32].b, 0.001));
        float level = saturate(dot(P[32].rgb, float3(0.299, 0.587, 0.114)) * 1.2);
        c = 1.0 - (1.0 - saturate(c)) * (1.0 - saturate(tint * (air * level * P[31].w)) * keep);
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
    float alpha = 1.0;
    if (P[0].z > 0.5) { // for depthOfField, which comes next
        bool bar = min(vUv.y, 1.0 - vUv.y) < P[0].w;
        alpha = bar ? 0.0 : keep;
    }
    return float4(saturate(c), alpha);
}
)FX";

} // namespace Fast
