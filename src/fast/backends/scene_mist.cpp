#include <algorithm>

#include "fast/backends/scene_art.h"
#include "fast/backends/scene_view.h"

// Mist (MistBank in Water.h), drawn on the far side of a box around it, so it also works from within.

namespace Fast {
namespace {

struct MistValues {
    ViewValues view;
    alignas(16) float uDepth[2];
    alignas(16) float uScreen[2];
    alignas(16) float uLeast[3];
    alignas(16) float uMost[3];
    alignas(16) float uRound;
    alignas(16) float uThick;
    alignas(16) float uUnder; // how far under water the eye is; negative: above it
    alignas(16) float uColor[3];
    alignas(16) float uWind[2];
    alignas(16) float uTime;
};

const std::string kMistFragment = R"GLSL(
// Clouds, 0..1, that change shape while they drift.
float clouds(vec3 p, float size) {
    vec2 at = p.xz / size + p.y / size * vec2(0.8, -0.6) - uWind * uTime * 14.0 / size;
    at += (vec2(hills(at * 0.6 + uTime * 0.021), hills(at * 0.6 + 40.0 - uTime * 0.017)) - 0.5) * 1.1;
    return hills(at) * 0.55 + hills(at * 2.3 + 11.0 + uTime * 0.03) * 0.3 + hills(at * 4.9 - uTime * 0.05) * 0.15;
}
float thick(vec3 p) {
    if (uRound > 0.5) {
        vec2 from = (p.xz - (uLeast.xz + uMost.xz) * 0.5) / ((uMost.xz - uLeast.xz) * 0.5);
        float h = (p.y - uLeast.y) / (uMost.y - uLeast.y), n = clouds(p, 260.0);
        float r = length(from) + (0.5 - n) * 0.5;
        return (1.0 - smoothstep(0.35, 0.95, r)) * (1.0 - smoothstep(0.1, 0.95, h + (0.5 - n) * 0.7)) *
               smoothstep(0.2, 0.7, n);
    }
    vec2 in2 = min(p.xz - uLeast.xz, uMost.xz - p.xz);
    float n = clouds(vec3(p.x, p.y * 0.5, p.z), 210.0);
    float top = (uMost.y - uLeast.y) * smoothstep(0.25, 0.8, n);
    return smoothstep(0.0, 80.0, min(in2.x, in2.y)) * (1.0 - smoothstep(top * 0.2, top + 1.0, p.y - uLeast.y)) *
           smoothstep(0.22, 0.62, n) * (1.0 - smoothstep(1300.0, 2300.0, length(p - uEye)));
}

// Never 0, to divide by it.
float away(float x) {
    return abs(x) < 1e-4 ? 1e-4 : x;
}

void fragmentMain() {
    // It lies on the water, and its straight edge would show from below.
    float dry = 1.0 - smoothstep(-4.0, 3.0, uUnder);
    if (dry <= 0.0 || (uRound < 0.5 && uEye.y < uLeast.y)) {
        DISCARD;
        return;
    }
    vec3 ray = vPos - uEye; // 1: the side of the box this was drawn on
    vec3 safe = vec3(away(ray.x), away(ray.y), away(ray.z));
    vec3 a = (uLeast - uEye) / safe, b = (uMost - uEye) / safe;
    vec3 near = min(a, b), far = max(a, b);
    float from = max(max(near.x, max(near.y, near.z)), 0.0), to = min(far.x, min(far.y, far.z));
    if (to <= from || 1.0 < (from + to) * 0.5) {
        DISCARD;
        return;
    }
    float d = SAMPLE_DEPTH(uBehind, gl_FragCoord.xy / uScreen);
    float bottom = d > 0.99999 ? 1e6 : uDepth.y / min(d * 2.0 - 1.0 - uDepth.x, -1e-9);
    to = min(to, bottom / transformed(uMatrix, vec4(mix(vPos, uEye, 0.0005), 1.0)).w);
    if (to <= from) {
        DISCARD;
        return;
    }
    const int steps = 18;
    float jitter = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    float part = (to - from) / float(steps), all = 0.0;
    for (int i = 0; i < steps; i++) {
        all += thick(uEye + ray * (from + part * (float(i) + jitter)));
    }
    float shows = 1.0 - exp(-all * part * length(ray) * uThick);
    oColor = vec4(uColor, shows * 0.8 * dry);
}
)GLSL";

SharedShader MistShader() {
    SharedShader shader;
    shader.name = "mist";
    shader.corners = WaterCorners();
    shader.values = WithView({
        SHADER_VALUE(MistValues, uDepth, 2), SHADER_VALUE(MistValues, uScreen, 2), SHADER_VALUE(MistValues, uLeast, 3),
        SHADER_VALUE(MistValues, uMost, 3),  SHADER_VALUE(MistValues, uRound, 1),  SHADER_VALUE(MistValues, uThick, 1),
        SHADER_VALUE(MistValues, uUnder, 1), SHADER_VALUE(MistValues, uColor, 3),  SHADER_VALUE(MistValues, uWind, 2),
        SHADER_VALUE(MistValues, uTime, 1),
    });
    shader.valuesSize = sizeof(MistValues);
    shader.varyings = SurfaceVaryings();
    shader.pictures = { { "uBehind", true } };
    shader.vertex = kSurfaceVertex;
    shader.fragment = std::string(kShaderChance) + kShaderHills + kMistFragment;
    return shader;
}

std::vector<WaterFrame::Corner> Box(const float (&least)[3], const float (&most)[3]) {
    static const uint8_t kSides[36] = { 0, 1, 3, 0, 3, 2, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4,
                                        2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 3, 7, 1, 7, 5 };
    std::vector<WaterFrame::Corner> box(std::size(kSides));
    for (size_t i = 0; i < box.size(); i++) {
        for (int c = 0; c < 3; c++) {
            box[i].pos[c] = (kSides[i] >> c) & 1 ? most[c] : least[c];
        }
    }
    return box;
}

} // namespace

void MistArt::Draw(int fbId, const std::vector<MistBank>& banks, const WaterField& field, const WaterFrame& frame) {
    if (mProgram.Failed() || !mPainter.CanCopy(fbId) || !mPainter.Start(fbId)) {
        return;
    }
    const PaintId program = mProgram.Get(mPainter, MistShader());
    if (program == 0) {
        mPainter.Finish();
        return;
    }
    if (mCorners == 0) {
        mCorners = mPainter.MakeBuffer(true);
    }
    mPainter.CopyDepth();

    MistValues values = {};
    values.view = ViewOf(frame, mPainter);
    std::copy_n(frame.depth, 2, values.uDepth);
    values.uScreen[0] = (float)mPainter.Width();
    values.uScreen[1] = (float)mPainter.Height();
    std::copy_n(field.wind, 2, values.uWind);
    values.uTime = frame.time;
    values.uUnder = frame.under;

    PaintLook look;
    look.blend = PaintBlend::Over;
    look.depthTest = false;
    mPainter.SetProgram(program);
    mPainter.SetLook(look);
    mPainter.SetPicture(0, ScenePainter::kDepthCopy);
    for (const MistBank& bank : banks) {
        // Only the part near the camera: a lake can be larger than the camera sees.
        const float reach = bank.round ? 1e6f : 2400.0f;
        const float least[3] = { std::max(bank.left, frame.eye[0] - reach), bank.bottom,
                                 std::max(bank.back, frame.eye[2] - reach) };
        const float most[3] = { std::min(bank.right, frame.eye[0] + reach), bank.top,
                                std::min(bank.front, frame.eye[2] + reach) };
        if (least[0] >= most[0] || least[2] >= most[2]) {
            continue;
        }
        std::copy_n(least, 3, values.uLeast);
        std::copy_n(most, 3, values.uMost);
        values.uRound = bank.round ? 1.0f : 0.0f;
        values.uThick = bank.thick;
        std::copy_n(bank.color, 3, values.uColor);
        const std::vector<WaterFrame::Corner> box = Box(least, most);
        mPainter.SetValues(&values, sizeof(values));
        mPainter.FillBuffer(mCorners, box.data(), box.size() * sizeof(WaterFrame::Corner));
        mPainter.SetCorners(0, mCorners);
        mPainter.Draw(0, (uint32_t)box.size());
    }
    mPainter.Finish();
}

} // namespace Fast
