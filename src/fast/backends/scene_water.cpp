#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

#include "fast/PostFx.h"
#include "fast/backends/scene_art.h"
#include "fast/backends/scene_view.h"

// Artist Hub water (Water.h).

namespace Fast {

struct WaterValues {
    ViewValues view;
    alignas(16) float uDepth[2];
    alignas(16) float uView[4];   // the viewport
    alignas(16) float uScreen[2]; // the framebuffer
    alignas(16) float uPainted;
    alignas(16) float uUnder;     // how far under water the eye is (less than 0: above it)
    alignas(16) float uWithin;    // 1: colouring all that's seen through the water the eye is in
    alignas(16) float uErase;     // 1: putting back the ground where the game drew water outside the water drawn in Blender
    alignas(16) float uFallCount;
    alignas(16) float uFalls[WaterFrame::kFalls][4]; // where waterfalls come down, and from how high
    alignas(16) float uRocksAt[4]; // where the map of the rocks starts, and 1 / how wide it is
    alignas(16) float uRocksHigh[4];
    alignas(16) float uRingCount;
    alignas(16) float uRings[WaterField::kRings][4]; // rings spreading over the water: where, and how wide
    alignas(16) float uRingStrong[WaterField::kRings][4];
    alignas(16) float uSolid;    // 1: the game hides the ground under it, so nobody knows how deep it is
    alignas(16) float uTropical; // 0 or 1: bright and turquoise, as by a warm beach
    alignas(16) float uPoison;   // 0..1: deep purple
    alignas(16) float uWaves;    // 0 or 1: waves wash up the shore
    alignas(16) float uWind[2];
    alignas(16) float uTime;
    alignas(16) float uLook[4]; // darkness, ripples, reflections, foam
    alignas(16) float uSun[4];  // its colour; how strongly it glints
    alignas(16) float uToSun[3];
    alignas(16) float uLight[3];
    alignas(16) float uZenith[3];
    alignas(16) float uHorizon[3];
};

namespace {

enum WaterPicture { kPicture, kBehind, kClear, kTypicalColor, kRockMap };

const std::string kWaterFragment = R"GLSL(
// Smooth random hills, 0..1, and how steep they are.
vec3 hills(vec2 p) {
    vec2 i = floor(p), f = p - i;
    vec2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0), du = 30.0 * f * f * (f * (f - 2.0) + 1.0);
    float a = chance(i), b = chance(i + vec2(1.0, 0.0)), c = chance(i + vec2(0.0, 1.0)), d = chance(i + vec2(1.0, 1.0));
    float k = a - b - c + d;
    return vec3(a + (b - a) * u.x + (c - a) * u.y + k * u.x * u.y, du * (vec2(b - a, c - a) + k * u.yx));
}
// Ripples `size` long running `turn` off the wind. Those too small to see from here are left out.
vec2 ripple(vec2 at, float size, float turn, float speed, float grain) {
    float s = sin(turn), c = cos(turn);
    vec2 along = vec2(uWind.x * c - uWind.y * s, uWind.x * s + uWind.y * c), across = vec2(-along.y, along.x);
    vec3 h = hills(vec2((dot(at, along) - uTime * speed) / size, dot(at, across) / (size * 2.6)) + turn * 37.0);
    return (along * h.y + across * h.z / 2.6) * (1.0 - smoothstep(0.25, 0.8, grain / size));
}
// Thin, milky foam in soft patches, 0..1.
float milky(vec2 p) {
    p += (vec2(hills(p * 0.8).x, hills(p * 0.8 + 31.0).x) - 0.5) * 1.2;
    float n = hills(p).x * 0.5 + hills(p * 2.1 + 7.0).x * 0.3 + hills(p * 4.6 + 19.0).x * 0.2;
    return smoothstep(0.46, 0.72, n);
}
// How far up the sand wave number n gets there. Every wave is its own size and shape.
float reach(vec2 at, float n) {
    vec2 own = vec2(chance(vec2(n, 3.7)), chance(vec2(n, 8.1))) * 60.0;
    float lumps = hills(at / 85.0 + own).x * 0.6 + hills(at / 34.0 + own.yx).x * 0.4;
    float size = chance(vec2(n, 5.3));
    return (2.0 + 13.0 * lumps) * mix(0.3, 1.0, size);
}
// One wave after the other: how far up the water is, and how far up the sand is still wet. Each runs up quickly and
// slides back slowly.
vec2 waves(vec2 at, float pace, float which) {
    float t = uTime * pace + hills(vec2(uTime * pace * 0.7, which)).x * 0.9 + hills(at / 420.0 + which).x * 1.6;
    float n = floor(t), wave = t - n, crest = mix(0.2, 0.4, chance(vec2(n, which)));
    n += which * 50.0;
    float up = smoothstep(0.0, crest, wave), now = reach(at, n);
    return vec2(up * (1.0 - smoothstep(crest, 1.0, wave)) * now,
                max(up * now, reach(at, n - 1.0) * (1.0 - smoothstep(0.1, 1.0, wave))));
}
// How far the sea has drawn back from its own edge right now, in height (0 or less): the waves run back up to where
// the water begins, never past it over the dry sand. Two sets of waves that don't keep time with each other.
// highest: how far up it is still wet.
float swash(vec2 at, OUT(float) highest) {
    float rest = 0.5 + 2.0 * hills(at / 60.0 + uTime * 0.03).x;
    vec2 a = waves(at, 0.11, 3.0), b = waves(at, 0.071, 11.0);
    highest = min((rest + max(a.y, b.y)) * 0.4 - 4.0, 0.0);
    return min((rest + max(a.x, b.x)) * 0.4 - 4.0, 0.0);
}
vec3 white() {
    return min(mix(uLight, all3(dot(uLight, all3(0.34))), 0.75 - 0.6 * smoothstep(0.0, 0.12, uLight.b - uLight.r)), all3(1.0));
}
// Foam on something: white in this light, and always clearly brighter than what it lies on.
vec3 foamOn(vec3 ground) {
    vec3 light = white();
    return min(max(light, light / max(max(light.r, max(light.g, light.b)), 0.01) * dot(ground, vec3(0.299, 0.587, 0.114)) * 2.1),
               all3(1.0));
}
// The colour of the game's water, as far as it was seen yet.
vec3 typicalColour() {
    vec4 seen = SAMPLE_LEVEL(uTypical, all2(0.5), 0.0);
    return seen.rgb + (1.0 - clamp(seen.a, 0.0, 1.0)) * white() * mix(vec3(0.18, 0.32, 0.36), vec3(0.14, 0.42, 0.44), uTropical);
}
// What lies under that much water.
vec3 throughWater(vec3 under, float deep) {
    vec3 typical = typicalColour();
    // The average of poison's swirls is greyer than they look.
    typical = mix(typical, max(mix(all3(dot(typical, all3(0.34))), typical, 1.8), all3(0.0)), uPoison);
    // Water that isn't blue or green is murky, and stays so: mud, poison.
    float murky = 1.0 - smoothstep(0.02, 0.10, max(typical.g, typical.b) - typical.r);
    murky = max(murky, smoothstep(0.0, 0.06, typical.r - typical.g));
    vec3 through = exp(-deep * (1.0 + 3.0 * murky) * (0.004 + uLook.x * mix(0.05, 0.03, uTropical)) *
                       mix(vec3(1.25, 0.85, 0.75), vec3(2.6, 0.6, 0.75), uTropical));
    vec3 color = under * mix(all3(1.0), typical / max(max(typical.r, max(typical.g, typical.b)), 0.01),
                                               0.5 * (1.0 - through));
    float far = 1.0 - exp(-deep * uLook.x * 0.012);
    vec3 body = mix(vec3(0.42, 0.60, 0.70), mix(vec3(0.35, 1.0, 0.86), vec3(0.12, 0.62, 0.66), far), uTropical);
    body = mix(body, all3(mix(0.62, 0.85, uPoison)), murky * (1.0 - uTropical));
    color = mix(typical * mix(all3(0.8), body, min(uLook.x * 1.6, 1.0)), color, through);
    // Yellow light, as at sunrise and sunset, would make turquoise look full of algae: green goes over into blue. Goes
    // by the light alone, so it comes and goes as slowly as that does.
    float yellow = clamp(1.0 - uLight.b / max(max(uLight.r, uLight.g), 0.01), 0.0, 1.0);
    float least = 0.95 + 0.55 * yellow;
    float green = (0.7 * color.g + 0.3 * color.b) / (0.7 + 0.3 * least);
    vec3 turquoise = color.b < least * color.g ? vec3(color.r, green, least * green) : color;
    return mix(color, turquoise, uTropical * smoothstep(0.0, 0.4, 1.0 - through.g)); // also where it is shallow
}
// shallow: how deep it is with the swash; straight: without.
float foam(vec2 at, float shallow, float straight, float level, float grain, float slope) {
    float size = uLook.w * 2.0 * mix(0.14, 1.0, level);
    // Measured across the sand, not in height: on a nearly flat beach a little height is a long way.
    float gentle = clamp(slope / 0.05, 0.15, 1.0);
    float lumps = hills(at / 24.0 + uWind * uTime * 0.05).x * 0.6 + hills(at / 8.5 - uWind * uTime * 0.07).x * 0.4;
    // A ragged front, thick here and thin there.
    float front = 1.0 - smoothstep(0.35, 1.0, shallow / max(gentle * size * (0.5 + 8.0 * lumps * lumps), 0.01));
    front *= 1.0 - smoothstep(0.3, 0.7, slope) * uWaves; // a hard line on steep rock, which has its own (rocks)
    float there = clamp(1.0 - straight / (26.0 * size + 0.01), 0.0, 1.0) * level;
    float patches = there > 0.01 ? milky(at / 48.0 + uWind * uTime * 0.05) * smoothstep(0.0, 0.7, there) : 0.0;
    return max(front * mix(0.55, 0.85, uWaves), patches * mix(0.34, 0.45 * smoothstep(0.3, 4.0, shallow), uWaves)) * smoothstep(0.0, 0.7, shallow) * (1.0 - smoothstep(6.0, 16.0, grain));
}
// How far away what's drawn there is, along the view.
float behind(vec2 uv) {
    float d = SAMPLE_DEPTH(uBehind, uv);
    return d > 0.99999 ? 1e6 : uDepth.y / min(d * 2.0 - 1.0 - uDepth.x, -1e-9);
}
vec3 onScreen(vec3 p) { // where, and how far away
    vec4 clip = transformed(uMatrix, vec4(p, 1.0));
    return vec3((uView.xy + (clip.xy / clip.w * 0.5 + 0.5) * uView.zw) / uScreen, clip.w);
}
float inside(vec2 uv) { // 0 at the edge of the screen
    vec2 edge = min(uv, 1.0 - uv);
    return smoothstep(0.0, 0.08, min(edge.x, edge.y));
}

// What the water mirrors in direction r. a: whether that's scenery, which hides the sun.
vec4 mirrored(vec3 from, vec3 r) {
    vec3 sky = mix(uHorizon, uZenith, sqrt(clamp(r.y, 0.0, 1.0)));
    vec4 far = transformed(uMatrix, vec4(r, 0.0));
    if (far.w > 0.001) {
        vec2 uv = (uView.xy + (far.xy / far.w * 0.5 + 0.5) * uView.zw) / uScreen;
        if (behind(uv) > 1e5) {
            sky = mix(sky, SAMPLE_LEVEL(uPicture, uv, 0.0).rgb, inside(uv));
        }
    }
    float before = 0.0, at = 8.0;
    for (int i = 0; i < 26; i++) {
        vec3 q = onScreen(from + r * at);
        if (q.z < 1.0 || inside(q.xy) <= 0.0) {
            break;
        }
        float there = behind(q.xy);
        if (there < q.z && q.z - there < (at - before) * 1.5 + 12.0) {
            float near = before, beyond = at;
            for (int k = 0; k < 5; k++) {
                float middle = (near + beyond) * 0.5;
                q = onScreen(from + r * middle);
                if (behind(q.xy) < q.z) {
                    beyond = middle;
                } else {
                    near = middle;
                }
            }
            q = onScreen(from + r * beyond);
            float sure = inside(q.xy);
            return vec4(mix(sky, SAMPLE_LEVEL(uPicture, q.xy, 0.0).rgb, sure), sure);
        }
        before = at;
        at *= 1.28;
    }
    return vec4(sky, 0.0);
}

// How much of the lens is in the water where this pixel looks through it: near the surface the water comes up the
// picture, instead of being all there from one moment to the next.
float lens(vec3 to) {
    float ahead = length(to) / max((transformed(uMatrix, vec4(uEye + to, 1.0))).w, 0.001); // of one step into the picture
    vec3 p = to / max(length(to), 0.001) * ahead * 14.0;
    float wave = (hills((uEye + p * 3.0).xz / 22.0 + uTime * 0.5).x - 0.5) * 2.5;
    return smoothstep(-1.4, 1.4, uUnder - p.y + wave);
}
// The ground as seen through that much water: the deeper, the softer, so shadows on it lose their hard edges.
vec3 belowWater(vec3 P, vec2 uv, float deep, float away) {
    vec3 sum = SAMPLE_LEVEL(uClear, uv, 0.0).rgb;
    float size = min(deep * 0.5, 24.0), all = 1.0;
    if (size < 0.5) {
        return sum;
    }
    vec2 from = onScreen(P).xy;
    for (int i = 0; i < 16; i++) {
        float turn = float(i) * 2.39996323, far = size * sqrt((float(i) + 0.5) / 16.0);
        vec2 to = uv + onScreen(P + vec3(cos(turn), 0.0, sin(turn)) * far).xy - from;
        // Not what stands in the water.
        float counts = inside(to) > 0.0 && behind(to) > away ? 1.0 : 0.0;
        sum += SAMPLE_LEVEL(uClear, to, 0.0).rgb * counts;
        all += counts;
    }
    return sum / all;
}
// How near rocks and walls in the water are: 1 right at one. From a map of where they are, so it's the same from everywhere.
float rocks(vec3 P) {
    vec4 near = SAMPLE_LEVEL(uRocks, (P.xz - uRocksAt.xy) * uRocksAt.zw, 0.0);
    return dot(near, step(abs(uRocksHigh - P.y), all4(12.0)));
}
// The surface seen from under water: what's above it shows through where you look up, bent by the ripples. Further off
// it mirrors the water under it instead.
void fromBelow(vec3 P) {
    vec2 here = gl_FragCoord.xy / uScreen, at = P.xz;
    vec3 to = P - uEye;
    float far = length(to), grain = sqrt(length(dFdx(at)) * length(dFdy(at)));
    to /= max(far, 0.001);
    vec2 slope = ripple(at, 150.0, 0.3, 30.0, grain) * 0.5 + ripple(at, 64.0, -0.45, 24.0, grain) * 0.8 +
                 ripple(at, 31.0, 0.6, 17.0, grain) * 0.9 + ripple(at, 13.0, -0.8, 11.0, grain) * 0.7;
    slope *= uLook.y * 0.3;
    vec3 seen = onScreen(P), bent = onScreen(P + vec3(slope.x, 0.0, slope.y) * 45.0);
    vec2 uv = inside(bent.xy) > 0.0 && behind(bent.xy) > seen.z ? bent.xy : here;
    vec3 mirror = throughWater(white() * 0.6, 110.0);
    mirror *= 1.0 + clamp(dot(slope, to.xz) * 1.6, -0.35, 0.6);
    vec3 above = throughWater(SAMPLE_LEVEL(uClear, uv, 0.0).rgb, 12.0) + white() * 0.04;
    float through = smoothstep(0.10, 0.75, to.y - dot(slope, to.xz) * 1.5);
    // Hardly anything shows at a flat angle, or a waterfall would end in a hard white edge where the surface does.
    vec3 color = mix(mirror, above, 0.06 + 0.87 * through);
    color = mix(color, throughWater(white() * 0.6, 200.0), 1.0 - exp(-far / 1500.0));
    float fog = clamp(dot(uDepthRow, vec4(P, 1.0)) / max(seen.z, 0.001) * uFog.x + uFog.y, 0.0, 1.0);
    color = mix(SAMPLE_LEVEL(uPicture, here, 0.0).rgb, color, 1.0 - fog);
    // Where the lens is still above water the game's own water goes too, or it would colour all of that.
    oColor = vec4(uUnder > -500.0 ? mix(SAMPLE_LEVEL(uClear, here, 0.0).rgb, color, lens(P - uEye)) : color, 1.0);
}

// What the camera sees through the water it is in, that far away: the further, the more.
vec3 within(vec3 seen, vec3 to, float way) {
    float up = normalize(to).y;
    way = up > 0.0001 ? min(way, max(uUnder, 0.0) / up) : way; // only as far as the surface
    return throughWater(mix(seen, throughWater(white() * 0.6, 200.0), 0.12), way * 0.13 * (1.0 - exp(-way / 500.0))); // clear close by
}
void fromWithin() {
    vec2 here = gl_FragCoord.xy / uScreen;
    vec3 to = vPos - uEye; // a triangle around the whole view
    float way = min(behind(here), 4000.0) * length(to) / max((transformed(uMatrix, vec4(vPos, 1.0))).w, 0.001);
    oColor = vec4(within(SAMPLE_LEVEL(uPicture, here, 0.0).rgb, to, way), lens(to));
}

)GLSL"
    // In two pieces: Windows allows about 16000 characters in one.
    R"GLSL(
void fragmentMain() {
    if (uWithin > 0.5) {
        fromWithin();
        return;
    }
    // Where this view meets the surface (below what's drawn, where it is raised for the waves).
    vec3 P = vPos;
    if (vPos.y > vSurface + 0.001 && abs(uEye.y - vPos.y) > 0.001) {
        P = uEye + (vPos - uEye) * ((uEye.y - vSurface) / (uEye.y - vPos.y));
    }
    if (uEye.y < P.y) {
        // Under water only the surface right above counts, not that of a higher pool further on.
        if (uErase > 0.5 || vStrip.z > 0.0 || uEye.y >= vSurface || (uUnder > 0.0 && vSurface > uEye.y + uUnder + 15.0)) {
            DISCARD;
            return;
        }
        fromBelow(P);
        return;
    }
    if (uErase > 0.5) {
        // The game's own water, outside the water drawn in Blender: the ground as it was before it.
        oColor = vec4(SAMPLE_LEVEL(uClear, gl_FragCoord.xy / uScreen, 0.0).rgb, 1.0);
        return;
    }
    // Everything here depends only on where it is in the world, never on which triangle draws it: the game's own
    // and the strips past its edges give the same colour where they meet, so no edge of theirs can show.
    vec2 here = gl_FragCoord.xy / uScreen;
    vec3 picture = SAMPLE_LEVEL(uPicture, here, 0.0).rgb;
    vec3 clear = SAMPLE_LEVEL(uClear, here, 0.0).rgb;
    vec4 seen = transformed(uMatrix, vec4(P, 1.0));
    float fog = clamp(dot(uDepthRow, vec4(P, 1.0)) / max(seen.w, 0.001) * uFog.x + uFog.y, 0.0, 1.0);
    float away = (transformed(uMatrix, vec4(P, 1.0))).w;
    float bottom = behind(here);
    vec3 look = uEye - P;
    look /= max(length(look), 0.001);

    vec3 ground = mix(uEye, P, bottom / away);
    vec2 at = P.xz;
    float grain = sqrt(length(dFdx(at)) * length(dFdy(at)));
    vec3 facing = cross(dFdx(ground), dFdy(ground));
    float up = abs(facing.y) / max(length(facing), 0.0001);
    float level = smoothstep(0.3, 0.8, up); // 0: a wall, a post, someone wading
    // 0: a level floor. A pool with one is shallow all over, but has no beach. The sea always has one.
    float beach = uWaves > 0.5 ? 1.0 : smoothstep(0.015, 0.06, sqrt(max(1.0 - up * up, 0.0)) / max(up, 0.01));
    float under = P.y - ground.y; // how deep the ground is under the surface
    float highest = 0.0, risen = 0.0;
    if (under < 30.0 && uSolid < 0.5 && uWaves > 0.5) {
        // Where the waves run up the sand: found on the sand itself, which is where the surface meets it.
        // Only up ground that rises out of the water: not onto a flat rock just above it. Water drawn in Blender ends
        // where it was drawn to, and there a level triangle in the sand would stay dry between wet ones.
        float rising = vStrip.z < -0.5 ? 1.0 : smoothstep(0.003, 0.012, sqrt(max(1.0 - up * up, 0.0)) / max(up, 0.01));
        risen = swash(ground.xz, highest) * level * mix(rising, 1.0, smoothstep(-1.0, 0.0, under));
        highest *= level * mix(rising, 1.0, smoothstep(-1.0, 0.0, under));
        if (vStrip.z < -0.5) {
            // Drawn in Blender: its Waves weight says how far up they run, down to none at its outer edge.
            risen *= vStrip.x;
            highest *= vStrip.x;
        }
    }
    // Past the game's own water it's drawn over everything in front too, so the waves can run up the sand: what's
    // above the surface and dry, such as someone standing in it, isn't touched, nor is a drop to lower ground (a
    // pool's rim above the sea).
    // Past the game's own water it only goes on where the ground stays just under the surface, as at a shore it
    // stopped short of, and fades out softly where the ground drops away. Not up the side of a rock.
    float goesOn = vStrip.z > 0.0 ? (1.0 - smoothstep(2.0, 4.0, under)) * level : 1.0;
    if (uSolid < 0.5 && (under + highest <= 0.0 || goesOn <= 0.0)) {
        if (under <= 0.0 || vStrip.z > 0.0) {
            DISCARD;
            return;
        }
        // Dry for now: the sand without the game's own water.
        oColor = vec4(clear, 1.0);
        return;
    }
    float shallow = under + risen * (1.0 - smoothstep(0.0, 30.0, under));
    float straight = max(under, 0.0) * mix(12.0, 1.0, beach);
    shallow = max(shallow, 0.0) * mix(12.0, 1.0, beach) + min(shallow, 0.0);

    vec2 slope = ripple(at, 150.0, 0.3, 30.0, grain) * 0.5 + ripple(at, 64.0, -0.45, 24.0, grain) * 0.8 +
                 ripple(at, 31.0, 0.6, 17.0, grain) * 0.9 + ripple(at, 13.0, -0.8, 11.0, grain) * 0.7;
    slope *= uLook.y * 0.24 * smoothstep(0.0, 4.0, shallow);
    // Rings around what moves in it: three ridges one behind the other, only where there's water right now.
    float ridges = 0.0;
    for (int i = 0; i < int(uRingCount); i++) {
        vec2 off = at - uRings(i).xz;
        float far = length(off), part = far / max(uRings(i).w, 0.1);
        if (part < 1.05 && abs(P.y - uRings(i).y) < 20.0) {
            float bend = (hills(off / 9.0 + float(i) * 5.0).x - 0.5) * 0.06, high = 0.0, tips = 0.0;
            for (int k = 0; k < 3; k++) {
                float from = (part + bend - 0.92 + float(k) * 0.2) / 0.035;
                float ridge = exp(-from * from) * (1.0 - float(k) * 0.25);
                high += ridge;
                tips -= ridge * from;
            }
            float much = uRingStrong(i) * smoothstep(0.0, 1.5, shallow);
            slope += off / max(far, 0.01) * tips * much * 0.35;
            ridges += high * much;
        }
    }
    vec3 normal = normalize(vec3(-slope.x, 1.0, -slope.y));

    // The ground under it, shifted by the ripples.
    vec2 uv = here;
    float deep = P.y - mix(uEye.y, P.y, bottom / away);
    vec3 bent = onScreen(P + vec3(normal.x, 0.0, normal.z) * clamp(deep, 0.0, 60.0) * 1.2);
    float bentBottom = behind(bent.xy);
    if (inside(bent.xy) > 0.0 && bentBottom > away && uSolid < 0.5) {
        uv = bent.xy;
        deep = P.y - mix(uEye.y, P.y, bentBottom / away);
    }
    // Where waterfalls come down, and which way is off them. All of them count, the nearest most: going by the nearest
    // alone would draw a line halfway between two.
    float fall = 1e6, tall = 1e6, all = 0.0;
    vec2 dir = all2(0.0);
    for (int i = 0; i < int(uFallCount); i++) {
        vec2 off = P.xz - uFalls(i).xz;
        float off2d = length(off), d = off2d + abs(P.y - uFalls(i).y) * 4.0;
        float counts = exp(-d / 90.0);
        fall = min(fall, d);
        // Only the pool it falls into, not the water that pool spills into.
        tall = min(tall, uFalls(i).w > 200.0 ? off2d + max(abs(P.y - uFalls(i).y) - 12.0, 0.0) * 200.0 : 1e6);
        dir += off / max(off2d, 20.0) * counts;
        all += counts;
    }
    dir /= max(all, 1e-12);
    deep = mix(clamp(deep + max(shallow, 0.0) - max(under, 0.0) * mix(12.0, 1.0, beach), 0.0, 3000.0), 150.0, uSolid);
    // The pool under a tall waterfall is kept clear by the fresh water: its bottom shows, however deep.
    float fresh = 1.0 - smoothstep(900.0, 1800.0, tall);
    // Not so clear that what swims in it looks as if it weren't in the water at all.
    float tints = min(deep, mix(deep, deep * 0.006 + 8.0 * (1.0 - exp(-deep / 25.0)), fresh));
    vec3 color = throughWater(uSolid < 0.5 ? belowWater(P, uv, deep * mix(1.0, 0.002, fresh), away) : SAMPLE_LEVEL(uClear, uv, 0.0).rgb, tints);
    // That pool is milky, like a mineral spring: light turquoise that what's in it fades into, however deep it is.
    color = mix(color, white() * vec3(0.34, 0.79, 0.76), fresh * 0.52 * (1.0 - exp(-deep / 130.0)));
    color = mix(color, picture, uPainted);

    vec3 r = reflect(-look, normal);
    r = normalize(vec3(r.x, max(r.y, 0.02), r.z));
    float shows = 0.04 + 0.96 * pow(1.0 - clamp(dot(look, normal), 0.0, 1.0), 3.5);
    // Only as deep as the wave is right now: nothing shines on the sand it left.
    float wet = uWaves > 0.5 ? min(under, shallow) : under;
    shows *= uLook.z * 1.6 * max(smoothstep(0.0, 25.0, wet), uSolid);
    if (shows > 0.002) {
        vec4 mirror = mirrored(P, r);
        // Tall waterfalls are drawn after the water: their light in it, broken up by the ripples.
        float bright = 0.0;
        for (int i = 0; i < int(uFallCount); i++) {
            vec2 to = uFalls(i).xz - P.xz;
            float t = dot(to, r.xz) / max(dot(r.xz, r.xz), 1e-4), up = P.y + r.y * t;
            if (uFalls(i).w > 200.0 && t > 0.0) {
                bright = max(bright, (1.0 - smoothstep(60.0, 190.0, length(to - r.xz * t))) *
                                         (1.0 - smoothstep(0.7, 1.0, (up - uFalls(i).y) / uFalls(i).w)));
            }
        }
        mirror.rgb = mix(mirror.rgb, white() * vec3(0.72, 0.95, 0.97), bright * 0.85);
        color = mix(color, mirror.rgb, clamp(shows, 0.0, 0.95));
        // Sparkles with a crisp edge, in a soft shine. The smallest ripples only matter here: they break the sun up.
        vec2 fine = (ripple(at, 8.5, 1.1, 10.0, grain) + ripple(at, 4.7, -0.2, 8.0, grain)) * uLook.y * 0.3;
        vec3 rough = reflect(-look, normalize(normal + vec3(-fine.x, 0.0, -fine.y)));
        float sun = max(dot(r, uToSun), 0.0);
        float sparkle = smoothstep(0.988, 0.992, dot(rough, uToSun)) + pow(sun, 40.0) * 0.1;
        color += mix(uSun.rgb, all3(dot(uSun.rgb, all3(0.34))), 0.3) * uSun.a * sparkle * (1.0 - mirror.a) *
                 smoothstep(0.0, 0.12, uToSun.y) * max(smoothstep(0.0, 10.0, wet), uSolid);
    }
    color = mix(color, foamOn(color), min(ridges * 0.35, 0.5));
    if (uWaves > 0.5 && uLook.w > 0.0 && grain < 12.0 && under > 0.0) {
        // Foam where the sea washes against rocks and cliffs: torn patches that come and go, never a line round them.
        float beside = smoothstep(0.0, 0.9, rocks(P));
        if (beside > 0.0) {
            vec2 drift = at + uWind * uTime * 1.5;
            float lumps = hills(drift / 37.0).x * 0.52 + hills(drift / 14.0 + 7.0).x * 0.35 + hills(drift / 6.0 + 3.0).x * 0.13;
            float swell = sin(uTime * 0.7 + hills(at / 170.0).x * 12.0) * 0.07;
            float washes = smoothstep(0.46, 1.0, lumps + swell + (beside - 0.5) * 0.55) * smoothstep(0.05, 0.6, beside);
            color = mix(color, foamOn(color), washes * min(uLook.w * 1.6, 0.8) * smoothstep(0.0, 3.0, under) *
                                                              (1.0 - smoothstep(6.0, 12.0, grain)));
        }
    }
    if (uSolid < 0.5) {
        // Wet: darker where the water is shallow, and on the sand a wave left behind.
        color *= 1.0 - 0.13 * smoothstep(0.0, 2.0, under + highest) * (1.0 - smoothstep(0.0, 30.0, under));
        // Never darker than what it lies on, or it would be a dark line on bright sand at sunset.
        color = mix(color, foamOn(color), foam(ground.xz, shallow, straight, level, grain,
                                         sqrt(max(1.0 - up * up, 0.0)) / max(up, 0.01)));
    }

    // Where a waterfall comes down, the water churns white, and the foam drifts off it in patches that thin out.
    if (fall < 700.0 && uSolid < 0.5) {
        // Boiling right under it, ragged at its edge.
        float boil = hills(P.xz / 34.0 + vec2(uTime * 0.9, -uTime * 0.7)).x * hills(P.xz / 75.0 - uTime * 0.35).x;
        float churn = 1.0 - smoothstep(40.0, 190.0, fall + (boil - 0.3) * 140.0);
        // Patches pushed outwards: two layers, each fading out as it has gone far enough and back in from where it
        // started, so it keeps going without stretching.
        float streaks = 0.0;
        for (int k = 0; k < 2; k++) {
            float age = fract(uTime * 0.12 + float(k) * 0.5);
            vec2 p = P.xz - dir * age * 110.0 + float(k) * 31.7;
            float patches = hills(p / 48.0).x * 0.6 + hills(p / 17.0 + 5.3).x * 0.4;
            streaks += smoothstep(0.58, 0.74, patches) * (1.0 - abs(age * 2.0 - 1.0));
        }
        streaks *= 1.0 - smoothstep(150.0, 600.0, fall);
        float deepEnough = smoothstep(0.0, 6.0, under); // not on the dry rocks round it
        // Chaotic: foam thrown about in torn clumps, with the water showing between them.
        // Two layers again, each soon starting over, or going outwards would draw it into swirls.
        float torn = 0.0;
        for (int k = 0; k < 2; k++) {
            float turn = uTime * 0.55 + float(k) * 0.5, age = fract(turn);
            vec2 c = P.xz - dir * age * 42.0 + vec2(chance(vec2(floor(turn), float(k))), chance(vec2(float(k), floor(turn)))) * 900.0;
            c += (vec2(hills(c / 15.0).x, hills(c / 15.0 + 17.0).x) - 0.5) * 9.0;
            float clumps = hills(c / 17.0).x * 0.42 + hills(c / 7.5).x * 0.33 +
                           hills(c / 3.2).x * 0.25 * (1.0 - smoothstep(1.0, 3.0, grain));
            torn += clumps * (1.0 - abs(age * 2.0 - 1.0));
        }
        float near = 1.0 - smoothstep(45.0, 165.0, fall + (boil - 0.3) * 60.0);
        torn = smoothstep(0.66 - 0.44 * near, 0.86 - 0.36 * near, torn) * smoothstep(0.0, 0.3, near);
        float froth = max(mix(churn * 0.3, 0.95, torn), streaks * 0.5) * deepEnough;
        // Full of air: not as clear as still water.
        color = mix(color, throughWater(clear, 400.0), 0.5 * (1.0 - smoothstep(60.0, 220.0, fall)) * deepEnough);
        color = mix(color, white(), clamp(froth, 0.0, 0.95));
    }
    // Starts from the bare sand at its edge, or what's left of the game's own water would draw a straight line there.
    float begins = uSolid < 0.5 && uWaves > 0.5 ? smoothstep(0.0, 2.0, under) : 1.0;
    color = mix(mix(clear, picture, begins), mix(clear, color, goesOn * begins), 1.0 - fog);
    if (uUnder > 0.0) {
        // Lower water, seen from inside a pool above it.
        color = mix(color, within(color, P - uEye, length(P - uEye)), lens(P - uEye));
    }
    oColor = vec4(color, 1.0);
}
)GLSL";

SharedShader WaterShader() {
    SharedShader shader;
    shader.name = "water";
    shader.corners = WaterCorners();
    shader.values = WithView({
        SHADER_VALUE(WaterValues, uDepth, 2),      SHADER_VALUE(WaterValues, uView, 4),
        SHADER_VALUE(WaterValues, uScreen, 2),     SHADER_VALUE(WaterValues, uPainted, 1),
        SHADER_VALUE(WaterValues, uUnder, 1),      SHADER_VALUE(WaterValues, uWithin, 1),
        SHADER_VALUE(WaterValues, uErase, 1),      SHADER_VALUE(WaterValues, uFallCount, 1),
        SHADER_LIST(WaterValues, uFalls, 4, WaterFrame::kFalls),
        SHADER_VALUE(WaterValues, uRocksAt, 4),    SHADER_VALUE(WaterValues, uRocksHigh, 4),
        SHADER_VALUE(WaterValues, uRingCount, 1),
        SHADER_LIST(WaterValues, uRings, 4, WaterField::kRings),
        SHADER_LIST(WaterValues, uRingStrong, 1, WaterField::kRings),
        SHADER_VALUE(WaterValues, uSolid, 1),      SHADER_VALUE(WaterValues, uTropical, 1),
        SHADER_VALUE(WaterValues, uPoison, 1),     SHADER_VALUE(WaterValues, uWaves, 1),
        SHADER_VALUE(WaterValues, uWind, 2),       SHADER_VALUE(WaterValues, uTime, 1),
        SHADER_VALUE(WaterValues, uLook, 4),       SHADER_VALUE(WaterValues, uSun, 4),
        SHADER_VALUE(WaterValues, uToSun, 3),      SHADER_VALUE(WaterValues, uLight, 3),
        SHADER_VALUE(WaterValues, uZenith, 3),     SHADER_VALUE(WaterValues, uHorizon, 3),
    });
    shader.valuesSize = sizeof(WaterValues);
    shader.varyings = SurfaceVaryings();
    // WaterPicture. uClear: the picture before the game drew its water, the same for all of it in a picture; uTypical:
    // the colour of the game's water, on average; uRocks: how near the rocks are, for the height of water each of its
    // colours is for.
    shader.pictures = { { "uPicture" }, { "uBehind", true }, { "uClear" }, { "uTypical" }, { "uRocks" } };
    shader.vertex = kSurfaceVertex;
    shader.fragment = std::string(kShaderChance) + kWaterFragment;
    return shader;
}

// The colours of the game's water, in 64 x 64 points.
constexpr int kFewPoints = 64;

const std::string kTypicalFragment = R"GLSL(
void fragmentMain() {
    vec2 uv = gl_FragCoord.xy / 64.0;
    vec3 water = SAMPLE_LEVEL(uPicture, uv, 0.0).rgb;
    float counts = max(smoothstep(0.03, 0.15, distance(water, SAMPLE_LEVEL(uClear, uv, 0.0).rgb)), uSolid) * step(vFog, 0.5);
    oColor = vec4(water * counts, counts);
}
)GLSL";

struct TypicalValues {
    ViewValues view;
    alignas(16) float uSolid;
};

SharedShader TypicalShader() {
    SharedShader shader;
    shader.name = "the colour of water";
    shader.corners = WaterCorners();
    shader.values = WithView({ SHADER_VALUE(TypicalValues, uSolid, 1) });
    shader.valuesSize = sizeof(TypicalValues);
    shader.varyings = SurfaceVaryings();
    shader.pictures = { { "uPicture" }, { "uClear" } };
    shader.vertex = kSurfaceVertex;
    shader.fragment = kTypicalFragment;
    return shader;
}

// Over everything there is.
const std::string kWholeVertex = R"GLSL(
void vertexMain() {
    gl_Position = vec4(aCorner.xy, 0.0, 1.0);
}
)GLSL";
const std::vector<WaterFrame::Corner> kWholeCorners = { { { -1.0f, -1.0f } }, { { 3.0f, -1.0f } }, { { -1.0f, 3.0f } } };

const std::string kSmoothFragment = R"GLSL(
void fragmentMain() {
    vec4 all = SAMPLE_LEVEL(uPicture, all2(0.5), 6.0);
    oColor = vec4(all.rgb / max(all.a, 0.0001), all.a > 0.002 ? uPass : 0.0);
}
)GLSL";

struct SmoothValues {
    alignas(16) float uPass;
};

SharedShader SmoothShader() {
    SharedShader shader;
    shader.name = "the average colour of water";
    shader.corners = WaterCorners();
    shader.values = { SHADER_VALUE(SmoothValues, uPass, 1) };
    shader.valuesSize = sizeof(SmoothValues);
    shader.pictures = { { "uPicture" } };
    shader.vertex = kWholeVertex;
    shader.fragment = kSmoothFragment;
    return shader;
}

SharedShader ClearShader() {
    SharedShader shader;
    shader.name = "clearing marks";
    shader.corners = WaterCorners();
    shader.valuesSize = 0;
    shader.vertex = kWholeVertex;
    shader.fragment = "void fragmentMain() {\n    oColor = all4(0.0);\n}\n";
    return shader;
}

// Marks on the picture while water is laid over it.
constexpr uint8_t kAll = 0xFF;
constexpr uint8_t kEarlier = 0x80; // the shape from Blender shows there, or water was laid there before in this picture
constexpr uint8_t kThisTime = 0x01;

PaintLook Laid(const PaintStencil& stencil = {}) {
    PaintLook look;
    look.blend = PaintBlend::Over;
    look.stencil = stencil;
    return look;
}

PaintStencil Mark(uint8_t mark) {
    return { PaintStencil::When::Always, PaintStencil::Then::Replace, mark, mark, mark };
}

PaintStencil Where(uint8_t mark, uint8_t of, PaintStencil::Then then = PaintStencil::Then::Keep) {
    return { PaintStencil::When::Equal, then, mark, of, then == PaintStencil::Then::Keep ? (uint8_t)0 : kAll };
}

// The rings now. The game moves them on 20 times a second; in between they go on from where they were.
void FillRings(const WaterField& field, WaterValues& values) {
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    size_t count = 0;
    for (const WaterField::Ring& ring : field.rings) {
        if (now - ring.since < 0.3 && count < WaterField::kRings) {
            const float t = std::clamp((float)(now - ring.since) * 20.0f, 0.0f, 1.0f);
            std::copy_n(ring.pos, 3, values.uRings[count]);
            values.uRings[count][3] = ring.wide[0] + (ring.wide[1] - ring.wide[0]) * t;
            values.uRingStrong[count++][0] = ring.strong[0] + (ring.strong[1] - ring.strong[0]) * t;
        }
    }
    values.uRingCount = field.waves ? (float)count : 0.0f;
}

WaterValues ValuesFor(const WaterField& field, const WaterFrame& frame, ScenePainter& painter) {
    WaterValues values = {};
    values.view = ViewOf(frame, painter);
    std::copy_n(frame.depth, 2, values.uDepth);
    std::copy_n(painter.Viewport(), 4, values.uView);
    values.uScreen[0] = (float)painter.Width();
    values.uScreen[1] = (float)painter.Height();
    std::copy_n(field.wind, 2, values.uWind);
    values.uTime = frame.time;
    values.uPainted = field.painted;
    values.uSolid = frame.solid ? 1.0f : 0.0f;
    values.uTropical = field.tropical ? 1.0f : 0.0f;
    values.uPoison = field.poison;
    values.uWaves = field.waves ? 1.0f : 0.0f;
    values.uUnder = frame.under;
    const WaterField::Rocks& rocks = field.rocks;
    const float at[4] = { rocks.left, rocks.back, 1.0f / (rocks.size * std::max(rocks.width, 1)),
                          1.0f / (rocks.size * std::max(rocks.height, 1)) };
    std::copy_n(at, 4, values.uRocksAt);
    std::copy_n(rocks.surfaces, 4, values.uRocksHigh);
    const float look[4] = { field.darkness, field.ripples, field.reflections, field.foam };
    std::copy_n(look, 4, values.uLook);
    std::copy_n(field.sun, 3, values.uSun);
    values.uSun[3] = field.glints * 2.0f;
    std::copy_n(field.toSun, 3, values.uToSun);
    std::copy_n(field.light, 3, values.uLight);
    std::copy_n(field.zenith, 3, values.uZenith);
    std::copy_n(field.horizon, 3, values.uHorizon);
    const size_t falls = std::min(frame.falls.size(), WaterFrame::kFalls);
    for (size_t i = 0; i < falls; i++) {
        std::copy(frame.falls[i].begin(), frame.falls[i].end(), values.uFalls[i]);
    }
    values.uFallCount = (float)falls;
    FillRings(field, values);
    return values;
}

// A triangle that fills the view, a little in front of the camera. Empty when the view is flat.
std::vector<WaterFrame::Corner> ViewTriangle(const WaterFrame& frame) {
    // The view's directions: the matrix's columns for x, y and w, turned around.
    const float(&m)[4][4] = frame.matrix;
    float a[3][3];
    for (int c = 0; c < 3; c++) {
        a[0][c] = m[c][0], a[1][c] = m[c][1], a[2][c] = m[c][3];
    }
    const auto cross = [](const float* p, const float* q, float* out) {
        out[0] = p[1] * q[2] - p[2] * q[1], out[1] = p[2] * q[0] - p[0] * q[2], out[2] = p[0] * q[1] - p[1] * q[0];
    };
    float inverse[3][3];
    cross(a[1], a[2], inverse[0]), cross(a[2], a[0], inverse[1]), cross(a[0], a[1], inverse[2]);
    const float size = a[0][0] * inverse[0][0] + a[0][1] * inverse[0][1] + a[0][2] * inverse[0][2];
    if (fabsf(size) < 1e-12f) {
        return {};
    }
    std::vector<WaterFrame::Corner> corners;
    for (const auto& [x, y] : { std::pair{ -1.0f, -1.0f }, { 3.0f, -1.0f }, { -1.0f, 3.0f } }) {
        WaterFrame::Corner corner{};
        for (int c = 0; c < 3; c++) {
            corner.pos[c] = frame.eye[c] + 100.0f * (inverse[0][c] * x + inverse[1][c] * y + inverse[2][c]) / size;
        }
        corners.push_back(corner);
    }
    return corners;
}

} // namespace

// Makes everything on first use. False when that failed.
bool WaterArt::Ready() {
    if (mProgram.Get(mPainter, WaterShader()) == 0 || mTypicalProgram.Get(mPainter, TypicalShader()) == 0 ||
        mSmoothProgram.Get(mPainter, SmoothShader()) == 0 || mClearProgram.Get(mPainter, ClearShader()) == 0) {
        return false;
    }
    if (mCorners == 0) {
        mCorners = mPainter.MakeBuffer(true);
        mWhole = mPainter.MakeBuffer(false);
        mPainter.FillBuffer(mWhole, kWholeCorners.data(), kWholeCorners.size() * sizeof(WaterFrame::Corner));
        PaintPicture few;
        few.kind = PaintPicture::Kind::Halves;
        few.width = few.height = kFewPoints;
        few.smooth = false;
        few.levels = true;
        few.target = true;
        mFew = mPainter.MakePicture(few, nullptr);
        PaintPicture typical = few;
        typical.width = typical.height = 1;
        typical.levels = false;
        mTypical = mPainter.MakePicture(typical, nullptr);
        mPainter.DrawInto(mTypical, true); // nothing seen yet
        mPainter.DrawInto(0, false);
    }
    return true;
}

bool WaterArt::Prepare(int fbId, bool first) {
    if (mProgram.Failed() || !mPainter.CanCopy(fbId) || !mPainter.Start(fbId)) {
        return false;
    }
    if (mClear == 0) {
        PaintPicture look;
        look.kind = PaintPicture::Kind::LikeFrame;
        mClear = mPainter.MakePicture(look, nullptr);
        mNow = mPainter.MakePicture(look, nullptr);
        mBefore = mPainter.MakePicture(look, nullptr);
    }
    if (first) {
        mPainter.CopyDepth();
    }
    mPainter.CopyFrame(first ? mClear : mNow);
    mPainter.Finish();
    return true;
}

void WaterArt::FillCorners(const std::vector<WaterFrame::Corner>& corners) {
    mPainter.FillBuffer(mCorners, corners.data(), corners.size() * sizeof(WaterFrame::Corner));
    mPainter.SetCorners(0, mCorners);
}

// The colour of the game's water. It changes slowly, so the Artist Hub's doesn't flicker as the camera turns.
void WaterArt::FindTypical(const WaterFrame& frame) {
    TypicalValues values = {};
    values.view = ViewOf(frame, mPainter);
    values.uSolid = frame.solid ? 1.0f : 0.0f;
    PaintLook look;
    look.alpha = true;
    look.depthTest = false;
    mPainter.DrawInto(mFew, true);
    mPainter.SetProgram(mTypicalProgram.Get(mPainter, TypicalShader()));
    mPainter.SetLook(look);
    mPainter.SetValues(&values, sizeof(values));
    mPainter.SetPicture(0, mBefore);
    mPainter.SetPicture(1, mClear);
    FillCorners(frame.corners);
    mPainter.Draw(0, (uint32_t)frame.corners.size());

    // Right away when water comes into view again after a while, such as in a new place.
    const unsigned int now = GetPostFxSettings().worldFrame;
    const SmoothValues smooth = { now - mTypicalFrame > 10 ? 1.0f : 0.04f };
    mTypicalFrame = now;
    look.blend = PaintBlend::Average; // its alpha: how much was seen
    mPainter.DrawInto(mTypical, false);
    mPainter.MakeLevels(mFew);
    mPainter.SetProgram(mSmoothProgram.Get(mPainter, SmoothShader()));
    mPainter.SetLook(look);
    mPainter.SetValues(&smooth, sizeof(smooth));
    mPainter.SetPicture(0, mFew);
    mPainter.SetCorners(0, mWhole);
    mPainter.Draw(0, 3);
    mPainter.DrawInto(0, false);
}

// The map of the rocks in the water, handed over again when the game made another.
void WaterArt::TakeRocks(const WaterField::Rocks& rocks) {
    if (mRocks != 0 && mRocksVersion == rocks.version) {
        return;
    }
    mPainter.FreePicture(mRocks);
    const uint8_t none[4] = {};
    const bool any = !rocks.closeness.empty();
    PaintPicture look;
    look.width = any ? rocks.width : 1;
    look.height = any ? rocks.height : 1;
    mRocks = mPainter.MakePicture(look, any ? rocks.closeness.data() : none);
    mRocksVersion = rocks.version;
}

void WaterArt::ClearMarks(uint8_t which) {
    PaintLook look;
    look.color = false;
    look.depthTest = false;
    look.stencil = { PaintStencil::When::Always, PaintStencil::Then::Replace, 0, which, which };
    mPainter.SetProgram(mClearProgram.Get(mPainter, ClearShader()));
    mPainter.SetLook(look);
    mPainter.SetCorners(0, mWhole);
    mPainter.Draw(0, 3);
    mPainter.SetProgram(mProgram.Get(mPainter, WaterShader()));
}

// Colours what is seen through the water the camera is in.
void WaterArt::DrawWithin(const WaterFrame& frame, WaterValues& values) {
    const std::vector<WaterFrame::Corner> corners = ViewTriangle(frame);
    if (corners.empty()) {
        return;
    }
    PaintLook look = Laid();
    look.depthTest = false;
    values.uWithin = 1.0f;
    mPainter.SetLook(look);
    mPainter.SetValues(&values, sizeof(values));
    FillCorners(corners);
    mPainter.Draw(0, (uint32_t)corners.size());
    values.uWithin = 0.0f;
    mPainter.SetValues(&values, sizeof(values));
}

// Water drawn in Blender. The first time in a picture the whole shape (kEarlier where it shows); each time the game's
// own water of that moment is marked (kThisTime) and put back to the ground outside the shape, and where it was drawn
// over the shape, the shape goes there again.
void WaterArt::DrawShape(const WaterField& field, const WaterFrame& frame, WaterValues& values) {
    std::vector<WaterFrame::Corner> shape(field.shape.size());
    for (size_t i = 0; i < shape.size(); i++) {
        const auto& corner = field.shape[i];
        shape[i] = { { corner[0], corner[1], corner[2] }, { corner[3], 0.0f, -1.0f } };
    }
    const auto draw = [&](const std::vector<WaterFrame::Corner>& corners, const PaintLook& look, float erase) {
        values.uErase = erase;
        mPainter.SetValues(&values, sizeof(values));
        mPainter.SetLook(look);
        FillCorners(corners);
        mPainter.Draw(0, (uint32_t)corners.size());
    };
    // As high as the waves run up the sand (swash in kWaterFragment), where they may.
    values.view.uLift = field.waves ? 18.0f : 0.0f;
    ClearMarks(frame.layer == 0 ? kAll : kThisTime);
    if (frame.layer == 0) {
        draw(shape, Laid(Mark(kEarlier)), 0.0f);
    }
    if (!frame.corners.empty()) {
        PaintLook marking = Laid(Mark(kThisTime));
        marking.color = false;
        draw(frame.corners, marking, 1.0f);
        if (frame.layer > 0) {
            mPainter.SetPicture(kClear, mNow);
        }
        draw(frame.corners, Laid(Where(kThisTime, kEarlier | kThisTime)), 1.0f);
        if (frame.layer > 0) {
            mPainter.SetPicture(kClear, mClear);
            draw(shape, Laid(Where(kEarlier | kThisTime, kEarlier | kThisTime)), 0.0f);
        }
    }
    values.uErase = 0.0f;
}

// Over the game's own water, all of it in one go: its triangles first, then the strips past their edges. Each spot is
// drawn once (kThisTime), and all the water in a picture sees the ground as it was before the first of it (kEarlier:
// water was laid there before, so the picture there has it; the ground is mClear). Where none was, the ground is the
// picture just before this water, with whatever was drawn since the first.
void WaterArt::DrawGames(const WaterFrame& frame) {
    ClearMarks(frame.layer == 0 ? kAll : (uint8_t)~kEarlier);
    const std::vector<WaterFrame::Corner>& all = frame.shore.empty() ? frame.corners : frame.shore;
    const uint32_t own = (uint32_t)frame.corners.size(), past = (uint32_t)all.size() - own;
    FillCorners(all);
    // The game's own behind what's in front of it; past its edges over everything, as the waves run up the sand.
    const auto draw = [&](const PaintStencil& stencil) {
        PaintLook look = Laid(stencil);
        mPainter.SetLook(look);
        mPainter.Draw(0, own);
        if (past > 0) {
            look.depthTest = false;
            mPainter.SetLook(look);
            mPainter.Draw(own, past);
        }
    };
    if (frame.layer > 0) {
        draw(Where(kEarlier, kEarlier | kThisTime, PaintStencil::Then::Increase)); // both are set afterwards
        mPainter.SetPicture(kClear, mNow);
    }
    draw(Where(0, kEarlier | kThisTime, PaintStencil::Then::Invert)); // the same
}

void WaterArt::Draw(int fbId, const WaterField& field, const WaterFrame& frame) {
    if (mClear == 0 || !mPainter.CanCopy(fbId) || !mPainter.Start(fbId)) {
        return;
    }
    if (!Ready()) {
        mPainter.Finish();
        return;
    }
    mPainter.CopyFrame(mBefore);
    if (frame.layer == 0) {
        FindTypical(frame); // once a picture, or water laid later in it looks different
    }
    TakeRocks(field.rocks);
    WaterValues values = ValuesFor(field, frame, mPainter);
    mPainter.SetProgram(mProgram.Get(mPainter, WaterShader()));
    mPainter.SetValues(&values, sizeof(values));
    mPainter.SetPicture(kPicture, mBefore);
    mPainter.SetPicture(kBehind, ScenePainter::kDepthCopy);
    mPainter.SetPicture(kClear, mClear);
    mPainter.SetPicture(kTypicalColor, mTypical);
    mPainter.SetPicture(kRockMap, mRocks);
    if (frame.under > 0.0f && frame.layer == 0) {
        DrawWithin(frame, values); // the surface is further than all of it
    }
    if (frame.custom) {
        DrawShape(field, frame, values);
    } else {
        DrawGames(frame);
    }
    // From just above, over the surface: the lower part of the picture is in the water first.
    if (frame.layer == 0 && frame.under <= 0.0f && frame.under > -20.0f) {
        DrawWithin(frame, values);
    }
    mPainter.Finish();
}

} // namespace Fast
