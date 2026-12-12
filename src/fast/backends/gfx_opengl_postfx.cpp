// Artist Hub screen effects for the OpenGL backend: bloom, ambient occlusion, distance
// haze and colour grading, run on the finished game frame before it is shown.
#include "ship/window/Window.h"
#if defined(ENABLE_OPENGL) && !defined(USE_OPENGLES)

#include <stdio.h>
#include "fast/backends/gfx_opengl.h"

namespace Fast {
namespace {

#ifdef __APPLE__
#define POSTFX_GLSL_VERSION "#version 410 core\n"
#else
#define POSTFX_GLSL_VERSION "#version 130\n"
#endif

const char* kPostFxVs = POSTFX_GLSL_VERSION R"GLSL(
out vec2 vUv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    vUv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";

// Parameters, packed so the same layout serves every backend:
//  P[0] texel.xy, blur direction.xy
//  P[1] bloom strength, threshold, radius, pass
//  P[2] AO strength, AO radius, zNear, zFar
//  P[3] haze amount, haze distance, haze start, night
//  P[4] saturation, warmth, vignette, highlights
//  P[5] selective colour, yellow shift, yellow desaturation, red boost
//  P[6] golden hour, grading on, has HUD snapshot, has AO
//  P[7] has depth, adjustments on, has sky snapshot, sky amount
//  P[8] exposure (stops), contrast, highlights, shadows
//  P[9] whites, blacks, temperature, tint
//  P[10] vibrance, saturation
//  P[11] sky zenith colour
//  P[12] sky horizon colour, time (seconds)
//  P[13] camera forward, cloud cover
//  P[14] camera right (scaled to the screen edge)
//  P[15] camera up (scaled to the screen edge)
//  P[16] cloud colour, stars visible
//  P[17] sun direction, sun visible
//  P[18..19] colour mixer hue, P[20..21] saturation, P[22..23] luminance (8 bands each:
//            red, orange, yellow, green, aqua, blue, purple, magenta)
// Textures: 0 input, 1 half-size bloom, 2 quarter-size bloom, 3 HUD snapshot, 4 depth, 5 AO,
// 6 sky snapshot (the frame right after the skybox was drawn).
const char* kPostFxFs = POSTFX_GLSL_VERSION R"GLSL(
in vec2 vUv;
out vec4 oColor;
uniform vec4 P[24];
uniform sampler2D uTex0;
uniform sampler2D uTex1;
uniform sampler2D uTex2;
uniform sampler2D uTex3;
uniform sampler2D uTex4;
uniform sampler2D uTex5;
uniform sampler2D uTex6;

vec3 rgb2hsv(vec3 c) {
    vec4 K = vec4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
    vec4 p = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy), step(c.b, c.g));
    vec4 q = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx), step(p.x, c.r));
    float d = q.x - min(q.w, q.y);
    float e = 1.0e-10;
    return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x);
}

vec3 hsv2rgb(vec3 c) {
    vec4 K = vec4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0);
    vec3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www);
    return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y);
}

float linearDepth(float d) {
    float zNear = P[2].z, zFar = P[2].w;
    return zNear * zFar / (zFar - clamp(d, 0.0, 1.0) * (zFar - zNear));
}

vec3 box4(vec2 uv) {
    vec2 t = P[0].xy;
    vec3 c = texture(uTex0, uv + t * vec2(-0.5, -0.5)).rgb;
    c += texture(uTex0, uv + t * vec2(0.5, -0.5)).rgb;
    c += texture(uTex0, uv + t * vec2(-0.5, 0.5)).rgb;
    c += texture(uTex0, uv + t * vec2(0.5, 0.5)).rgb;
    return c * 0.25;
}

// Horizon-style ambient occlusion from the depth buffer, in inverse-depth space so
// silhouettes don't darken the background behind them.
float ambientOcclusion(vec2 uv, vec2 fragCoord) {
    float d0 = texture(uTex4, uv).r;
    if (d0 >= 0.9999) {
        return 0.0;
    }
    float radius = P[2].y;
    float z0 = linearDepth(d0);
    vec2 size = vec2(textureSize(uTex4, 0));
    vec2 px = 1.0 / size;
    float rpx = clamp(radius * 0.866 * size.y / z0, 2.0, 40.0);
    float a0 = 6.2831853 * fract(52.9829189 * fract(dot(fragCoord, vec2(0.06711056, 0.00583715))));
    float iz0 = 1.0 / z0;
    float izR = 1.0 / linearDepth(texture(uTex4, uv + vec2(px.x, 0.0)).r);
    float izL = 1.0 / linearDepth(texture(uTex4, uv - vec2(px.x, 0.0)).r);
    float izU = 1.0 / linearDepth(texture(uTex4, uv + vec2(0.0, px.y)).r);
    float izD = 1.0 / linearDepth(texture(uTex4, uv - vec2(0.0, px.y)).r);
    float gx = (abs(izR - iz0) < abs(iz0 - izL)) ? (izR - iz0) : (iz0 - izL);
    float gy = (abs(izU - iz0) < abs(iz0 - izD)) ? (izU - iz0) : (iz0 - izD);
    float occ = 0.0;
    for (int i = 0; i < 12; i++) {
        float t = (float(i) + 0.5) / 12.0;
        float a = a0 + float(i) * 2.39996323;
        vec2 off = vec2(cos(a), sin(a)) * (rpx * sqrt(t));
        float izP = max(iz0 + gx * off.x + gy * off.y, 1.0e-6);
        float iz1 = 1.0 / linearDepth(texture(uTex4, uv + off * px).r);
        float dz = 1.0 / izP - 1.0 / iz1;
        occ += step(0.04 * iz0, iz1 - izP) * (1.0 - smoothstep(radius, radius * 2.5, dz));
    }
    return occ / 12.0;
}

// Procedural sky, drawn in place of the game's: a horizon-to-zenith gradient in the colours
// of the time of day, with clouds on a flat layer overhead that stay fixed as the camera turns.
float hash(vec2 p) {
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);
}

float valueNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), f.x), mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), f.x),
               f.y);
}

float fbm(vec2 p) {
    float v = 0.0;
    float a = 0.5;
    for (int i = 0; i < 5; i++) {
        v += a * valueNoise(p);
        p = p * 2.03 + vec2(17.0, 9.0);
        a *= 0.5;
    }
    return v;
}

// View direction (game space, +Y up) through a screen position. Row 0 is the top of the screen.
vec3 viewDirection(vec2 uv) {
    vec2 ndc = vec2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    return normalize(P[13].xyz + ndc.x * P[14].xyz + ndc.y * P[15].xyz);
}

vec3 hash33(vec3 p) {
    return fract(sin(vec3(dot(p, vec3(127.1, 311.7, 74.7)), dot(p, vec3(269.5, 183.3, 246.1)),
                          dot(p, vec3(113.5, 271.9, 124.6)))) * 43758.5453);
}

// One layer of stars: at most one per cell of a grid around the sky, checked over the 8 cells
// nearest the view direction so none are cut off at cell edges.
float starLayer(vec3 d, float cells, float density, float radius) {
    vec3 p = d * cells;
    vec3 base = floor(p - 0.5);
    float light = 0.0;
    for (int i = 0; i < 8; i++) {
        vec3 cell = base + vec3(float(i & 1), float((i >> 1) & 1), float((i >> 2) & 1));
        vec3 h = hash33(cell);
        if (h.x > density) {
            continue;
        }
        vec3 star = normalize(cell + 0.2 + 0.6 * hash33(cell + 17.0));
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

vec3 drawSky(vec3 d) {
    float e = clamp(d.y, 0.0, 1.0);
    vec3 col = mix(P[12].rgb, P[11].rgb, pow(e, 0.6));
    // Stars at night, fewer and fainter toward the horizon.
    float starsVis = P[16].w * smoothstep(0.0, 0.30, d.y);
    if (starsVis > 0.0) {
        float stars = starLayer(d, 45.0, 0.008, 0.0026) + 0.5 * starLayer(d, 110.0, 0.002, 0.0016);
        col += vec3(1.0, 0.97, 0.94) * min(stars, 1.0) * 0.6 * starsVis;
    }
    // Sun, always the brightest thing in the sky: a blown-out white centre with a yellow-white
    // edge, a strong halo and a lens starburst (rays fixed to the screen), warmer while it is low.
    // It is drawn first, behind the clouds: it is in space and the clouds are not.
    float sunVis = P[17].w;
    float sunGlow = 0.0;
    float sunDisk = 0.0;
    vec3 glowC = vec3(1.0);
    if (sunVis > 0.0) {
        vec3 sd = normalize(P[17].xyz);
        float ang = acos(clamp(dot(d, sd), -1.0, 1.0));
        float low = 1.0 - smoothstep(0.03, 0.40, sd.y);
        const float radius = 0.07;
        // Yellow-white just outside the disk, paler further out; warmer while the sun is low.
        vec3 nearC = mix(vec3(1.00, 0.93, 0.76), vec3(1.00, 0.78, 0.45), low);
        vec3 farC = mix(vec3(1.00, 0.97, 0.90), vec3(1.00, 0.82, 0.56), low);
        glowC = mix(nearC, farC, smoothstep(radius, radius * 4.0, ang));
        // Starburst: the angle around the sun on screen.
        vec3 off = d - sd * dot(d, sd);
        float phi = atan(dot(off, normalize(P[15].xyz)), dot(off, normalize(P[14].xyz)));
        float rays = pow(abs(cos(phi * 4.0)), 24.0) * exp(-ang / 0.20)
                   + 0.5 * pow(abs(cos(phi * 4.0 + 0.3927)), 36.0) * exp(-ang / 0.10);
        sunGlow = 1.10 * exp(-ang / 0.09) + 0.45 * exp(-ang / 0.20) + 0.20 * exp(-ang / 0.50) + 0.7 * rays;
        col = 1.0 - (1.0 - col) * (1.0 - clamp(glowC * sunGlow * sunVis, 0.0, 1.0));
        sunDisk = (1.0 - smoothstep(radius * 0.4, radius, ang)) * sunVis;
        col = mix(col, vec3(1.0), sunDisk);
        // The diffuse light that comes through cloud: a soft patch without the rays.
        sunGlow = (0.9 * exp(-ang / 0.12) + 0.35 * exp(-ang / 0.30)) * sunVis;
    }
    float cover = P[13].w;
    if (cover > 0.001 && d.y > 0.0) {
        vec2 q = d.xz / (d.y + 0.08) * 1.2 + vec2(0.020, 0.008) * P[12].w;
        float n = fbm(q);
        float dens = smoothstep(1.0 - cover, 1.25 - cover, n) * smoothstep(0.0, 0.12, d.y);
        float shade = 0.80 + 0.20 * smoothstep(0.35, 0.85, fbm(q * 1.7 + 3.1));
        vec3 cloud = P[16].rgb * shade;
        // Clouds in front of the sun light up: its glow shows through as a bright patch and the
        // disk stays faintly visible, dimmer the thicker the cloud.
        cloud = 1.0 - (1.0 - cloud) * (1.0 - clamp(glowC * sunGlow * 0.55, 0.0, 1.0));
        cloud = mix(cloud, vec3(1.0), sunDisk * 0.35);
        col = mix(col, cloud, dens * 0.9);
    }
    return col;
}

vec3 grade(vec3 c, vec2 uv, float hud) {
    float keep = 1.0 - hud;
    float lum0 = dot(c, vec3(0.299, 0.587, 0.114));
    c *= 1.0 + P[4].w * smoothstep(0.45, 0.95, lum0) * keep;
    // Time of day: warm highlights around dusk and dawn, purple shadows at night.
    float golden = P[6].x * keep;
    float gl0 = dot(c, vec3(0.299, 0.587, 0.114));
    c *= mix(vec3(1.0), vec3(1.10, 0.97, 0.80), smoothstep(0.35, 0.90, gl0) * golden);
    c *= mix(vec3(1.0), vec3(0.95, 0.98, 1.04), (1.0 - smoothstep(0.05, 0.35, gl0)) * golden * 0.5);
    float night = P[3].w * keep;
    float nl = dot(c, vec3(0.299, 0.587, 0.114));
    vec3 purpleShadow = c * vec3(1.12, 0.90, 1.35) + vec3(0.015, 0.004, 0.040);
    c = mix(c, purpleShadow, (1.0 - smoothstep(0.05, 0.50, nl)) * night);
    // Saturation, warmth, vignette.
    float lum = dot(c, vec3(0.299, 0.587, 0.114));
    c = mix(vec3(lum), c, mix(1.0, P[4].x, keep));
    float warm = P[4].y * keep;
    c *= vec3(1.0 + warm, 1.0 + warm * 0.4, 1.0 - warm * 0.6);
    vec2 q = uv - 0.5;
    c *= 1.0 - P[4].z * dot(q, q) * 2.0 * keep;
    // Per-hue tweaks.
    float sel = P[5].x * keep;
    vec3 hsv = rgb2hsv(clamp(c, 0.0, 1.0));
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
    hsv.x = fract(hue);
    return hsv2rgb(hsv);
}

// Colour mixer band value: band i (0..7) of the 8 values starting at P[base].
float mixerBand(int base, int i) {
    return P[base + i / 4][i - (i / 4) * 4];
}

// Lightroom-style colour mixer. Each pixel's hue falls between two of the 8 band centres
// (red 0, orange 30, yellow 60, green 120, aqua 180, blue 240, purple 270, magenta 300 degrees)
// and takes their settings blended by how close it is. Greys are left alone.
vec3 colourMixer(vec3 c) {
    vec3 hsv = rgb2hsv(max(c, vec3(0.0)));
    float centres[9] = float[9](0.0, 30.0, 60.0, 120.0, 180.0, 240.0, 270.0, 300.0, 360.0);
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
    float hueAmt = mix(mixerBand(18, i), mixerBand(18, j), t);
    float satAmt = mix(mixerBand(20, i), mixerBand(20, j), t);
    float lumAmt = mix(mixerBand(22, i), mixerBand(22, j), t);
    // Colourful pixels get the full change; near-greys barely any.
    float colourful = smoothstep(0.02, 0.25, hsv.y);
    // Hue: up to half the way to the neighbouring band (about 15-30 degrees).
    hsv.x = fract(hsv.x + hueAmt * 0.5 * span / 360.0 * colourful + 1.0);
    hsv.y = clamp(hsv.y * (1.0 + satAmt * colourful), 0.0, 1.0);
    hsv.z = max(hsv.z * (1.0 + 0.5 * lumAmt * colourful), 0.0);
    return hsv2rgb(hsv);
}

// Lightroom-style basic adjustments on the finished image.
vec3 adjust(vec3 c, float hud) {
    float keep = 1.0 - hud;
    vec3 orig = c;
    c *= exp2(P[8].x);
    float temp = P[9].z, tint = P[9].w;
    c *= vec3(1.0 + 0.20 * temp, 1.0, 1.0 - 0.20 * temp);
    c *= vec3(1.0 + 0.10 * tint, 1.0 - 0.15 * tint, 1.0 + 0.10 * tint);
    c = (c - 0.5) * (1.0 + 0.6 * P[8].y) + 0.5;
    float l = max(dot(c, vec3(0.299, 0.587, 0.114)), 1.0e-4);
    float lift = 0.25 * P[8].w * (1.0 - smoothstep(0.0, 0.5, l))
               + 0.25 * P[8].z * smoothstep(0.5, 1.0, l)
               + 0.15 * P[9].x * smoothstep(0.7, 1.0, l)
               + 0.10 * P[9].y * (1.0 - smoothstep(0.0, 0.25, l));
    c *= max(l + lift, 0.0) / l;
    float lum = dot(c, vec3(0.299, 0.587, 0.114));
    float sat = max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
    c = mix(vec3(lum), c, 1.0 + P[10].x * (1.0 - clamp(sat, 0.0, 1.0)));
    c = mix(vec3(lum), c, 1.0 + P[10].y);
    c = colourMixer(c);
    return mix(orig, c, keep);
}

void main() {
    float pass = P[1].w;
    if (pass < 0.5) {
        // 0: bright pass, full size -> half size
        vec3 c = box4(vUv);
        float l = dot(c, vec3(0.299, 0.587, 0.114));
        oColor = vec4(c * smoothstep(P[1].y, P[1].y + 0.30, l), 1.0);
    } else if (pass < 1.5) {
        // 1: separable 9-tap gaussian (linear sampling)
        vec2 d = P[0].zw * P[0].xy;
        vec3 c = texture(uTex0, vUv).rgb * 0.2270270270;
        c += texture(uTex0, vUv + d * 1.3846153846).rgb * 0.3162162162;
        c += texture(uTex0, vUv - d * 1.3846153846).rgb * 0.3162162162;
        c += texture(uTex0, vUv + d * 3.2307692308).rgb * 0.0702702703;
        c += texture(uTex0, vUv - d * 3.2307692308).rgb * 0.0702702703;
        oColor = vec4(c, 1.0);
    } else if (pass < 2.5) {
        // 2: plain downsample
        oColor = vec4(box4(vUv), 1.0);
    } else if (pass < 3.5) {
        // 3: ambient occlusion term
        oColor = vec4(vec3(clamp(ambientOcclusion(vUv, gl_FragCoord.xy) * 2.0, 0.0, 1.0)), 1.0);
    } else if (pass < 4.5) {
        // 4: depth-aware blur of the AO term
        vec2 dd = P[0].zw * P[0].xy;
        float zc = linearDepth(texture(uTex4, vUv).r);
        float sumV = 0.0;
        float sumW = 0.0;
        for (int i = -4; i <= 4; i++) {
            vec2 uvs = vUv + dd * float(i);
            float zs = linearDepth(texture(uTex4, uvs).r);
            float w = exp(-float(i * i) * 0.12) * exp(-abs(zs - zc) / (0.03 * zc + 1.0));
            sumV += texture(uTex0, uvs).r * w;
            sumW += w;
        }
        oColor = vec4(vec3(sumV / max(sumW, 0.0001)), 1.0);
    } else {
        // 5: composite
        vec3 src = texture(uTex0, vUv).rgb;
        float hud = 0.0;
        if (P[6].z > 0.5) {
            vec3 d = abs(src - texture(uTex3, vUv).rgb);
            hud = step(0.012, max(d.r, max(d.g, d.b)));
        }
        float keep = 1.0 - hud;
        float radius = P[1].z;
        vec3 bloom = (texture(uTex1, vUv).rgb * (0.6 + 0.45 * (1.0 - radius))
                    + texture(uTex2, vUv).rgb * (0.9 * radius)) * P[1].x;
        bloom = min(bloom, vec3(1.0)) * keep;
        vec3 c = 1.0 - (1.0 - src) * (1.0 - bloom);
        // Sky: where the skybox still shows (compared with the frame taken right after it was
        // drawn) and, when depth is available, nothing solid was drawn. What the game drew over
        // the sky without depth (sun glare, stars, smoke, a water surface) is carried over as its
        // difference from the old sky; strong darkening is a solid object (leaves) and is kept.
        if (P[7].z > 0.5 && P[7].w > 0.0) {
            vec3 sky = texture(uTex6, vUv).rgb;
            vec3 delta = src - sky;
            float w;
            if (P[7].x > 0.5) {
                float darken = max(max(-delta.r, -delta.g), -delta.b);
                w = texture(uTex4, vUv).r >= 0.9999 ? 1.0 - smoothstep(0.12, 0.35, darken) : 0.0;
            } else {
                w = all(lessThan(abs(delta), vec3(0.012))) ? 1.0 : 0.0;
            }
            if (w > 0.0) {
                vec3 newSky = clamp(drawSky(viewDirection(vUv)) + delta, 0.0, 1.0);
                newSky = 1.0 - (1.0 - newSky) * (1.0 - bloom);
                c = mix(c, newSky, clamp(P[7].w, 0.0, 1.0) * keep * w);
            }
        }
        if (P[6].w > 0.5) {
            float ao = texture(uTex5, vUv).r * 0.5;
            c *= 1.0 - clamp(ao * P[2].x, 0.0, 0.85) * keep;
        }
        if (P[7].x > 0.5 && P[3].x > 0.0) {
            float d = texture(uTex4, vUv).r;
            if (d < 0.9999) {
                float dist = linearDepth(d);
                float amount = P[3].x * (1.0 - exp(-max(dist - P[3].z, 0.0) / P[3].y)) * keep;
                vec3 tint = mix(vec3(0.36, 0.58, 1.00), vec3(0.10, 0.12, 0.30), clamp(P[3].w, 0.0, 1.0));
                c = mix(c, mix(c * vec3(0.80, 0.92, 1.22), tint, 0.5), amount);
            }
        }
        if (P[6].y > 0.5) {
            c = grade(c, vUv, hud);
        }
        if (P[7].y > 0.5) {
            c = adjust(clamp(c, 0.0, 1.0), hud);
        }
        oColor = vec4(clamp(c, 0.0, 1.0), 1.0);
    }
}
)GLSL";

struct PostFxGL {
    bool initialized = false;
    bool failed = false;
    GLuint program = 0, vao = 0, fbo = 0, depthFbo = 0;
    GLint locP = -1;
    GLuint half0 = 0, half1 = 0, quarter0 = 0, quarter1 = 0, out = 0, ao0 = 0, ao1 = 0, depth = 0;
    GLuint menu0 = 0, menu1 = 0, menuHalf = 0, menuSmooth = 0;
    int width = 0, height = 0, depthWidth = 0, depthHeight = 0;
};
PostFxGL sFx;

GLuint Compile(GLenum type, const char* source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        GLsizei length = 0;
        glGetShaderInfoLog(shader, (GLsizei)sizeof(log), &length, log);
        fprintf(stderr, "[effects] shader compile failed: %s\n", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

bool InitEffects() {
    GLuint vs = Compile(GL_VERTEX_SHADER, kPostFxVs);
    GLuint fs = Compile(GL_FRAGMENT_SHADER, kPostFxFs);
    if (vs == 0 || fs == 0) {
        return false;
    }
    sFx.program = glCreateProgram();
    glAttachShader(sFx.program, vs);
    glAttachShader(sFx.program, fs);
    glLinkProgram(sFx.program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(sFx.program, GL_LINK_STATUS, &ok);
    if (!ok) {
        fprintf(stderr, "[effects] program link failed\n");
        return false;
    }
    sFx.locP = glGetUniformLocation(sFx.program, "P");
    glUseProgram(sFx.program);
    const char* names[7] = { "uTex0", "uTex1", "uTex2", "uTex3", "uTex4", "uTex5", "uTex6" };
    for (int i = 0; i < 7; i++) {
        glUniform1i(glGetUniformLocation(sFx.program, names[i]), i);
    }
    glGenVertexArrays(1, &sFx.vao);
    glGenFramebuffers(1, &sFx.fbo);
    return true;
}

void MakeTexture(GLuint& tex, int w, int h) {
    if (tex == 0) {
        glGenTextures(1, &tex);
    }
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

// One full-screen pass into `target`, reading textures 0..6 (0 = none).
void RunPass(GLuint target, int w, int h, float pass, const GLuint (&textures)[7], float params[24][4], float dx,
          float dy, float texelW, float texelH) {
    glBindFramebuffer(GL_FRAMEBUFFER, sFx.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
    glViewport(0, 0, w, h);
    for (int i = 0; i < 7; i++) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, textures[i] == target ? 0 : textures[i]);
    }
    params[0][0] = texelW;
    params[0][1] = texelH;
    params[0][2] = dx;
    params[0][3] = dy;
    params[1][3] = pass;
    glUniform4fv(sFx.locP, 24, &params[0][0]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

} // namespace

void* GfxRenderingAPIOGL::PostProcess(int fbId, const PostFxSettings& s) {
    const FramebufferOGL& fb = mFrameBuffers[fbId];
    const int w = (int)fb.width, h = (int)fb.height;
    const bool effects = s.runEffects && s.Any();
    if (fb.clrbuf == 0 || w < 16 || h < 16 || sFx.failed || (!effects && !s.menuBlur)) {
        return GetFramebufferTextureId(fbId);
    }
    if (!sFx.initialized) {
        sFx.initialized = true;
        if (!InitEffects()) {
            sFx.failed = true;
            fprintf(stderr, "[effects] screen effects disabled: setup failed\n");
            return GetFramebufferTextureId(fbId);
        }
    }

    auto snapshotOf = [&](int id) -> GLuint {
        if (id < 0 || (size_t)id >= mFrameBuffers.size()) {
            return 0;
        }
        const FramebufferOGL& snap = mFrameBuffers[id];
        return snap.width == fb.width && snap.height == fb.height ? snap.clrbuf : 0;
    };
    const GLuint snapshot = snapshotOf(s.hudSnapshotFb);
    const GLuint sky = s.modernSky ? snapshotOf(s.skySnapshotFb) : 0;

    // Save the state the game's renderer relies on.
    GLint prevProgram = 0, prevVao = 0, prevDrawFbo = 0, prevReadFbo = 0, prevActive = 0;
    GLint prevViewport[4] = { 0, 0, 0, 0 };
    GLint prevTex[7] = { 0, 0, 0, 0, 0, 0, 0 };
    GLboolean prevMask[4] = { GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE };
    glGetIntegerv(GL_CURRENT_PROGRAM, &prevProgram);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDrawFbo);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevReadFbo);
    glGetIntegerv(GL_VIEWPORT, prevViewport);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActive);
    for (int i = 0; i < 7; i++) {
        glActiveTexture(GL_TEXTURE0 + i);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex[i]);
    }
    glGetBooleanv(GL_COLOR_WRITEMASK, prevMask);
    const GLenum caps[5] = { GL_SCISSOR_TEST, GL_DEPTH_TEST, GL_BLEND, GL_CULL_FACE, GL_STENCIL_TEST };
    GLboolean prevCaps[5];
    for (int i = 0; i < 5; i++) {
        prevCaps[i] = glIsEnabled(caps[i]);
        glDisable(caps[i]);
    }
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

    const int hw = w / 2 > 1 ? w / 2 : 1, hh = h / 2 > 1 ? h / 2 : 1;
    const int qw = w / 4 > 1 ? w / 4 : 1, qh = h / 4 > 1 ? h / 4 : 1;
    if (sFx.width != w || sFx.height != h) {
        MakeTexture(sFx.half0, hw, hh);
        MakeTexture(sFx.half1, hw, hh);
        MakeTexture(sFx.quarter0, qw, qh);
        MakeTexture(sFx.quarter1, qw, qh);
        MakeTexture(sFx.out, w, h);
        MakeTexture(sFx.ao0, w, h);
        MakeTexture(sFx.ao1, w, h);
        MakeTexture(sFx.menuHalf, hw, hh);
        MakeTexture(sFx.menuSmooth, hw, hh);
        MakeTexture(sFx.menu0, qw, qh);
        MakeTexture(sFx.menu1, qw, qh);
        sFx.width = w;
        sFx.height = h;
    }

    // Depth (for AO, haze and finding the sky): copied out of the game's depth buffer. Multisampled
    // depth can't be read this way, so those effects are skipped with MSAA.
    bool hasDepth = false;
    const bool wantDepth = effects && (s.ambientOcclusion || s.haze || (s.modernSky && s.skyAmount > 0.0f));
    if (wantDepth && s.freezeDepth) {
        hasDepth = sFx.depth != 0 && sFx.depthWidth == w && sFx.depthHeight == h;
    } else if (wantDepth && fb.has_depth_buffer && fb.msaa_level <= 1 && fb.fbo != 0) {
        if (sFx.depthWidth != w || sFx.depthHeight != h) {
            if (sFx.depth == 0) {
                glGenTextures(1, &sFx.depth);
            }
            glBindTexture(GL_TEXTURE_2D, sFx.depth);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, w, h, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8,
                         nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            if (sFx.depthFbo == 0) {
                glGenFramebuffers(1, &sFx.depthFbo);
            }
            glBindFramebuffer(GL_FRAMEBUFFER, sFx.depthFbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, sFx.depth, 0);
            glDrawBuffer(GL_NONE);
            glReadBuffer(GL_NONE);
            sFx.depthWidth = w;
            sFx.depthHeight = h;
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fb.fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, sFx.depthFbo);
        glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
        hasDepth = true;
    }

    float P[24][4] = {};
    P[1][0] = s.bloom ? s.bloomStrength : 0.0f;
    P[1][1] = s.bloomThreshold;
    P[1][2] = s.bloomRadius < 0.0f ? 0.0f : (s.bloomRadius > 1.0f ? 1.0f : s.bloomRadius);
    P[2][0] = s.aoStrength;
    P[2][1] = s.aoRadius;
    P[2][2] = s.zNear;
    P[2][3] = s.zFar;
    P[3][0] = s.haze ? s.hazeAmount : 0.0f;
    P[3][1] = s.hazeDistance > 1.0f ? s.hazeDistance : 1.0f;
    P[3][2] = s.hazeStart;
    P[3][3] = s.grading ? s.night : 0.0f;
    P[4][0] = s.saturation;
    P[4][1] = s.warmth;
    P[4][2] = s.vignette;
    P[4][3] = s.highlights;
    P[5][0] = s.selectiveColor;
    P[5][1] = s.yellowShift;
    P[5][2] = s.yellowDesaturate;
    P[5][3] = s.redBoost;
    P[6][0] = s.grading ? s.goldenHour : 0.0f;
    P[6][1] = s.grading ? 1.0f : 0.0f;
    P[6][2] = snapshot != 0 ? 1.0f : 0.0f;
    P[7][0] = hasDepth ? 1.0f : 0.0f;
    P[7][1] = s.adjust ? 1.0f : 0.0f;
    P[7][2] = sky != 0 ? 1.0f : 0.0f;
    P[7][3] = s.haveCamera ? s.skyAmount : 0.0f;
    for (int i = 0; i < 3; i++) {
        P[11][i] = s.skyZenith[i];
        P[12][i] = s.skyHorizon[i];
        P[13][i] = s.camForward[i];
        P[14][i] = s.camRight[i];
        P[15][i] = s.camUp[i];
        P[16][i] = s.cloudColor[i];
        P[17][i] = s.sunDirection[i];
    }
    P[12][3] = s.skyTime;
    P[13][3] = s.cloudCover;
    P[16][3] = s.starsVisible;
    P[17][3] = s.sunVisible;
    P[8][0] = s.exposure;
    P[8][1] = s.contrast;
    P[8][2] = s.highlightsAdjust;
    P[8][3] = s.shadows;
    P[9][0] = s.whites;
    P[9][1] = s.blacks;
    P[9][2] = s.temperature;
    P[9][3] = s.tint;
    P[10][0] = s.vibrance;
    P[10][1] = s.saturationAdjust;
    for (int i = 0; i < 8; i++) {
        P[18 + i / 4][i % 4] = s.mixHue[i];
        P[20 + i / 4][i % 4] = s.mixSaturation[i];
        P[22 + i / 4][i % 4] = s.mixLuminance[i];
    }

    glUseProgram(sFx.program);
    glBindVertexArray(sFx.vao);
    const GLuint src = fb.clrbuf;
    const float tw = 1.0f / (float)w, th = 1.0f / (float)h;
    if (effects) {
        if (s.bloom) {
            // Bloom from the world only (the HUD snapshot) when there is one.
            RunPass(sFx.half0, hw, hh, 0.0f, { snapshot ? snapshot : src, 0, 0, 0, 0, 0, 0 }, P, 0, 0, tw, th);
            const float spread = 0.5f + 0.5f * P[1][2];
            const float hx = 1.0f / (float)hw, hy = 1.0f / (float)hh;
            RunPass(sFx.half1, hw, hh, 1.0f, { sFx.half0, 0, 0, 0, 0, 0, 0 }, P, spread, 0, hx, hy);
            RunPass(sFx.half0, hw, hh, 1.0f, { sFx.half1, 0, 0, 0, 0, 0, 0 }, P, 0, spread, hx, hy);
            RunPass(sFx.quarter0, qw, qh, 2.0f, { sFx.half0, 0, 0, 0, 0, 0, 0 }, P, 0, 0, hx, hy);
            const float qx = 1.0f / (float)qw, qy = 1.0f / (float)qh;
            for (int i = 0; i < 2; i++) {
                RunPass(sFx.quarter1, qw, qh, 1.0f, { sFx.quarter0, 0, 0, 0, 0, 0, 0 }, P, 1, 0, qx, qy);
                RunPass(sFx.quarter0, qw, qh, 1.0f, { sFx.quarter1, 0, 0, 0, 0, 0, 0 }, P, 0, 1, qx, qy);
            }
        }
        const GLuint depth = hasDepth ? sFx.depth : 0;
        if (hasDepth && s.ambientOcclusion) {
            RunPass(sFx.ao0, w, h, 3.0f, { 0, 0, 0, 0, depth, 0, 0 }, P, 0, 0, tw, th);
            RunPass(sFx.ao1, w, h, 4.0f, { sFx.ao0, 0, 0, 0, depth, 0, 0 }, P, 1, 0, tw, th);
            RunPass(sFx.ao0, w, h, 4.0f, { sFx.ao1, 0, 0, 0, depth, 0, 0 }, P, 0, 1, tw, th);
            P[6][3] = 1.0f;
        }
        RunPass(sFx.out, w, h, 5.0f,
             { src, s.bloom ? sFx.half0 : 0, s.bloom ? sFx.quarter0 : 0, snapshot, depth, P[6][3] > 0.5f ? sFx.ao0 : 0, sky },
             P, 0, 0, tw, th);
    }
    const GLuint shown = effects ? sFx.out : src;

    // Menu background: the shown frame blurred at a quarter of its size, then smoothed back up
    // to half size so it shows as a soft blur rather than blocks when stretched over the screen.
    if (s.menuBlur) {
        const float hx = 1.0f / (float)hw, hy = 1.0f / (float)hh;
        const float qx = 1.0f / (float)qw, qy = 1.0f / (float)qh;
        RunPass(sFx.menuHalf, hw, hh, 2.0f, { shown, 0, 0, 0, 0, 0, 0 }, P, 0, 0, tw, th);
        RunPass(sFx.menu0, qw, qh, 2.0f, { sFx.menuHalf, 0, 0, 0, 0, 0, 0 }, P, 0, 0, hx, hy);
        for (int i = 0; i < 2; i++) {
            RunPass(sFx.menu1, qw, qh, 1.0f, { sFx.menu0, 0, 0, 0, 0, 0, 0 }, P, 1.0f, 0, qx, qy);
            RunPass(sFx.menu0, qw, qh, 1.0f, { sFx.menu1, 0, 0, 0, 0, 0, 0 }, P, 0, 1.0f, qx, qy);
        }
        RunPass(sFx.menuHalf, hw, hh, 1.0f, { sFx.menu0, 0, 0, 0, 0, 0, 0 }, P, 0.5f, 0, qx, qy);
        RunPass(sFx.menuSmooth, hw, hh, 1.0f, { sFx.menuHalf, 0, 0, 0, 0, 0, 0 }, P, 0, 1.0f, hx, hy);
        GetPostFxSettings().menuBackdrop = (uintptr_t)sFx.menuSmooth;
    }

    // Restore the game's renderer state.
    for (int i = 0; i < 7; i++) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, (GLuint)prevTex[i]);
    }
    glActiveTexture((GLenum)prevActive);
    glColorMask(prevMask[0], prevMask[1], prevMask[2], prevMask[3]);
    for (int i = 0; i < 5; i++) {
        if (prevCaps[i]) {
            glEnable(caps[i]);
        } else {
            glDisable(caps[i]);
        }
    }
    glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);
    glBindVertexArray((GLuint)prevVao);
    glUseProgram((GLuint)prevProgram);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)prevDrawFbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)prevReadFbo);
    return effects ? (void*)(uintptr_t)sFx.out : GetFramebufferTextureId(fbId);
}

} // namespace Fast

#endif
