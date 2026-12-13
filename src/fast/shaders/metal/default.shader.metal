@prism(type='metal', name='Fast3D Metal Shader', version='1.0.0', description='Ported shader to prism', author='Emill & Prism Team')

#include <metal_stdlib>
using namespace metal;

// BEGIN VERTEX SHADER
struct FrameUniforms {
    int frameCount;
    float noiseScale;
    float2 pad;
    float4 shading[2];
};

struct DrawUniforms {
    int textureFiltering[6];
    @if(o_prim_depth)
    float prim_depth;
    @end
};

struct FragOut {
    float4 color [[color(0)]];
    @if(o_prim_depth)
    float depth [[depth(any)]];
    @end
};

struct Vertex {
    float4 position [[attribute(@{get_vertex_index()})]];
    @{update_floats(4)}
    @for(i in 0..2)
        @if(o_textures[i])
            float2 texCoord@{i} [[attribute(@{get_vertex_index()})]];
            @{update_floats(2)}
            @for(j in 0..2)
                @if(o_clamp[i][j])
                    @if(j == 0)
                        float texClampS@{i} [[attribute(@{get_vertex_index()})]];
                    @else
                        float texClampT@{i} [[attribute(@{get_vertex_index()})]];
                    @end
                    @{update_floats(1)}
                @end
            @end
        @end
    @end
    @if(o_fog)
        float4 fog [[attribute(@{get_vertex_index()})]];
        @{update_floats(4)}
    @end
    @if(o_grayscale)
        float4 grayscale [[attribute(@{get_vertex_index()})]];
        @{update_floats(4)}
    @end
    @for(i in 0..o_inputs)
        @if(o_alpha)
            float4 input@{i + 1} [[attribute(@{get_vertex_index()})]];
            @{update_floats(4)}
        @else
            float3 input@{i + 1} [[attribute(@{get_vertex_index()})]];
            @{update_floats(3)}
        @end
    @end
    @if(o_normals)
        // Tangent space: towards the eye ; w: which input is the lit vertex colour, negative when not cel shaded.
        float4 view [[attribute(@{get_vertex_index()})]];
        @{update_floats(4)}
        float3 lightA [[attribute(@{get_vertex_index()})]];
        @{update_floats(3)}
        float3 lightB [[attribute(@{get_vertex_index()})]];
        @{update_floats(3)}
        float3 colA [[attribute(@{get_vertex_index()})]];
        @{update_floats(3)}
        float3 colB [[attribute(@{get_vertex_index()})]];
        @{update_floats(3)}
    @end
};

struct ProjectedVertex {
    @for(i in 0..2)
        @if(o_textures[i])
            float2 texCoord@{i};
            @for(j in 0..2)
                @if(o_clamp[i][j])
                    @if(j == 0)
                        float texClampS@{i};
                    @else
                        float texClampT@{i};
                    @end
                @end
            @end
        @end
    @end
    @if(o_fog)
        float4 fog;
    @end
    @if(o_grayscale)
        float4 grayscale;
    @end
    @for(i in 0..o_inputs)
        @if(o_alpha)
            float4 input@{i + 1};
        @else
            float3 input@{i + 1};
        @end
    @end
    @if(o_normals)
        float4 view;
        float3 lightA;
        float3 lightB;
        float3 colA;
        float3 colB;
    @end
    float4 position [[position]];
};

vertex ProjectedVertex vertexShader(Vertex in [[stage_in]]) {
    ProjectedVertex out;
    @for(i in 0..2)
        @if(o_textures[i])
            out.texCoord@{i} = in.texCoord@{i};
            @for(j in 0..2)
                @if(o_clamp[i][j])
                    @if(j == 0)
                        out.texClampS@{i} = in.texClampS@{i};
                    @else
                        out.texClampT@{i} = in.texClampT@{i};
                    @end
                @end
            @end
        @end
    @end
    @if(o_fog)
        out.fog = in.fog;
    @end
    @if(o_grayscale)
        out.grayscale = in.grayscale;
    @end
    @for(i in 0..o_inputs)
         out.input@{i + 1} = in.input@{i + 1};
    @end
    @if(o_normals)
        out.view = in.view;
        out.lightA = in.lightA;
        out.lightB = in.lightB;
        out.colA = in.colA;
        out.colB = in.colB;
    @end
    out.position = in.position;
    return out;
}
// END - BEGIN FRAGMENT SHADER

float mod(float x, float y) {
    return float(x - y * floor(x / y));
}

float3 mod(float3 a, float3 b) {
    return float3(a.x - b.x * floor(a.x / b.x), a.y - b.y * floor(a.y / b.y), a.z - b.z * floor(a.z / b.z));
}

float4 mod(float4 a, float4 b) {
    return float4(a.x - b.x * floor(a.x / b.x), a.y - b.y * floor(a.y / b.y), a.z - b.z * floor(a.z / b.z), a.w - b.w * floor(a.w / b.w));
}

#define WRAP(x, low, high) mod((x)-(low), (high)-(low)) + (low)
#define TEX_OFFSET(tex, texSmplr, texCoord, off, texSize) tex.sample(texSmplr, texCoord - off / texSize)

float4 filter3point(thread const texture2d<float> tex, thread const sampler texSmplr, thread const float2& texCoord, thread const float2& texSize) {
    float2 offset = fract((texCoord * texSize) - float2(0.5));
    offset -= float2(step(1.0, offset.x + offset.y));
    float4 c0 = TEX_OFFSET(tex, texSmplr, texCoord, offset, texSize);
    float4 c1 = TEX_OFFSET(tex, texSmplr, texCoord, float2(offset.x - sign(offset.x), offset.y), texSize);
    float4 c2 = TEX_OFFSET(tex, texSmplr, texCoord, float2(offset.x, offset.y - sign(offset.y)), texSize);
    return c0 + abs(offset.x) * (c1 - c0) + abs(offset.y) * (c2 - c0);
}

float4 hookTexture2D(thread const texture2d<float> tex, thread const sampler texSmplr, thread const float2& uv, thread const float2& texSize, thread const int filtering) {
@if(o_three_point_filtering)
    if(filtering == @{FILTER_THREE_POINT}) {
        return filter3point(tex, texSmplr, uv, texSize);
    }
@end
    return tex.sample(texSmplr, uv);
}

float random(float3 value) {
    float random = dot(sin(value), float3(12.9898, 78.233, 37.719));
    return fract(sin(random) * 143758.5453);
}

@if(o_normals)
#define lerp mix
#define frac fract

// Cel shading: every light falls in one flat band: fully lit up to a hard edge, then shadow.
// Up to the end of shading is the same text in the OpenGL, DirectX and Metal shaders.
struct Relit {
    float3 shade; // replaces the vertex colour's light
    float3 glow;  // added to the finished colour
};

float celHash(float i) {
    return frac(sin((i - 289.0 * floor(i / 289.0)) * 12.9898) * 43758.5453);
}

// Brush strokes of uneven width and strength, 0..1, across one direction of the texture.
float celStrokes(float2 uv, float width) {
    float t = dot(uv, float2(0.866, 0.5)) * 28.0;
    float i = floor(t);
    float f = t - i;
    float stroke = lerp(celHash(i), celHash(i + 1.0), f * f * (3.0 - 2.0 * f));
    return lerp(stroke, 0.5, saturate(width * 28.0 - 0.5)); // too fine to see: the average
}

float3 celUnit(float3 v) {
    return v / max(length(v), 0.0001);
}

// A crisp edge would show a normal map's texels as steps, so blend 4x4 of them (a cubic B-spline) with four
// linear samples: at xy, zy, xw and zw of celTaps, the second of each pair by celTapWeight.
float2 celTapWeight(float2 uv, float2 size) {
    float2 f = frac(uv * size - 0.5);
    return (1.0 + 3.0 * f + 3.0 * f * f - 3.0 * f * f * f + f * f * f) / 6.0;
}

float4 celTaps(float2 uv, float2 size) {
    float2 i = floor(uv * size - 0.5);
    float2 f = uv * size - 0.5 - i;
    float2 high = celTapWeight(uv, size);
    float2 second = (4.0 - 6.0 * f * f + 3.0 * f * f * f) / 6.0;
    float2 fourth = f * f * f / 6.0;
    return float4(i - 0.5 + second / (1.0 - high), i + 1.5 + fourth / high) / float4(size, size);
}

// 1 up close, falling to 0 where a map's texels get too small to see and would only flicker.
float celDetail(float2 uvWidth, float2 size) {
    float2 texels = uvWidth * size;
    return saturate(1.5 - 0.5 * max(texels.x, texels.y));
}

// base: light without lights a and b. n, view, la, lb: tangent space. ca, cb: the lights' colours.
// p: edge, softness, shadow, rim.
Relit celShade(float3 base, float3 n, float3 view, float3 la, float3 lb, float3 ca, float3 cb, float strokes,
               float4 p, float highlight) {
    float3 v = celUnit(view);
    float3 a = celUnit(la);
    float3 b = celUnit(lb);
    float lumA = dot(ca, float3(0.299, 0.587, 0.114));
    float lumB = dot(cb, float3(0.299, 0.587, 0.114));
    float share = lumA / max(lumA + lumB, 0.0001);
    // The stronger light gets the hard edge and the weaker one stays smooth; equal lights share it.
    float keyA = smoothstep(0.35, 0.6, share);
    float keyB = smoothstep(0.35, 0.6, 1.0 - share);
    float dA = dot(n, a);
    float dB = dot(n, b);
    float softA = p.y + 0.75 * fwidth(dA);
    float softB = p.y + 0.75 * fwidth(dB);
    float bandA = smoothstep(p.x - softA, p.x + softA, dA) * saturate(lumA * 1000.0);
    float bandB = smoothstep(p.x - softB, p.x + softB, dB) * saturate(lumB * 1000.0);
    float lit = max(bandA * keyA, bandB * keyB);

    // Outlines: surfaces turned well away from the eye.
    float facing = 1.0 - abs(dot(n, v));
    float facingWidth = fwidth(facing) + 0.01;
    float outline = smoothstep(0.7 - facingWidth, 0.7 + facingWidth, facing);
    // Looking towards a light: how much of it comes from behind the model.
    float behindA = saturate(-dot(v, a));
    float behindB = saturate(-dot(v, b));
    float backA = saturate(1.0 - bandA - max(-dA, 0.0)) * facing * behindA;
    float backB = saturate(1.0 - bandB - max(-dB, 0.0)) * facing * behindB;
    float back = max(smoothstep(0.17, 0.23, backA) * keyA, smoothstep(0.17, 0.23, backB) * keyB);

    Relit r;
    r.shade = base * (1.0 - p.z * (1.0 - lit)) + ca * lerp(max(dA, 0.0), bandA * 0.9, keyA) +
              cb * lerp(max(dB, 0.0), bandB * 0.9, keyB);
    r.shade = saturate(r.shade * (1.0 + 2.0 * p.w * back));

    float3 sunA = ca * bandA * keyA;
    float3 sunB = cb * bandB * keyB;
    r.glow = (sunA + sunB) * 0.5 * p.w * outline;
    r.glow += (ca * behindA + cb * behindB) * 0.05 * p.w * outline * (1.0 - lit);

    // Highlights, where a surface mirrors the light towards the eye, broken up into strokes.
    float nv = dot(n, v);
    float sA = saturate(2.0 * nv * dA - dot(v, a)) * strokes * 0.6;
    float sB = saturate(2.0 * nv * dB - dot(v, b)) * strokes * 0.6;
    float hA = saturate(5.0 * sA - 1.0) + 0.35 * saturate(7.5 * sA - 0.5);
    float hB = saturate(5.0 * sB - 1.0) + 0.35 * saturate(7.5 * sB - 0.5);
    r.glow += (sunA * hA + sunB * hB) * 0.2 * highlight;
    return r;
}
// Material maps: red occlusion, green roughness, blue metal, alpha 1 - glow.
// One light's reflection: f0 is the colour of a surface seen head-on.
float3 materialShine(float3 n, float3 v, float3 l, float3 color, float3 f0, float rough, float cel) {
    float3 h = celUnit(l + v);
    float nl = saturate(dot(n, l));
    float nv = max(dot(n, v), 0.05);
    float nh = saturate(dot(n, h));
    float a = lerp(max(rough * rough, 0.03), 0.22 + 0.5 * rough, cel); // drawn shapes are broad
    float peak = a * a / (nh * nh * (a * a - 1.0) + 1.0); // 1 in the middle of the reflection
    float spread = 0.5 / (nl * (nv * (1.0 - a) + a) + nv * (nl * (1.0 - a) + a));
    float edge = pow(1.0 - saturate(dot(v, h)), 5.0);
    float3 smoothShine = (f0 + (1.0 - f0) * edge) * min(peak * peak / (a * a) * spread * nl, 4.0);
    // Cel shaded: a bright shape inside a dimmer one.
    float shape = smoothstep(0.42, 0.5, peak) + 0.4 * smoothstep(0.12, 0.17, peak);
    float3 flatShine = sqrt(f0) * shape * (1.0 - 0.8 * rough) * smoothstep(0.0, 0.05, nl);
    return color * lerp(smoothShine, flatShine, cel);
}

// texel: the finished colour; shade: the light in it; ambient: the part that comes from all around.
float3 materialColor(float3 texel, float3 shade, float3 ambient, float3 n, float3 view, float3 la, float3 lb,
                     float3 ca, float3 cb, float4 map, float shine, float cel) {
    float3 v = celUnit(view);
    float3 a = celUnit(la);
    float3 b = celUnit(lb);
    float rough = map.g;
    float metal = map.b;
    float3 albedo = saturate(texel / max(shade, float3(0.05, 0.05, 0.05)));
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metal);
    float gloss = saturate((1.0 - rough) * 10.0 + metal); // fully rough and not metal: nothing to add
    float3 reflected = materialShine(n, v, a, ca, f0, rough, cel) + materialShine(n, v, b, cb, f0, rough, cel);

    // The surroundings, brighter towards each light, as far as the surface mirrors them.
    float nv = saturate(dot(n, v));
    float3 r = 2.0 * dot(n, v) * n - v;
    float towardsA = 0.5 + 0.5 * dot(r, a);
    float towardsB = 0.5 + 0.5 * dot(r, b);
    towardsA = lerp(towardsA * towardsA, 0.5 * smoothstep(0.55, 0.57, towardsA) + 0.6 * smoothstep(0.8, 0.82, towardsA), cel);
    towardsB = lerp(towardsB * towardsB, 0.5 * smoothstep(0.55, 0.57, towardsB) + 0.6 * smoothstep(0.8, 0.82, towardsB), cel);
    float3 around = (ambient + 0.6 * (ca * towardsA + cb * towardsB)) * map.r;
    float4 k = rough * float4(-1.0, -0.0275, -0.572, 0.022) + float4(1.0, 0.0425, 1.04, -0.04);
    float k2 = min(k.x * k.x, exp2(-9.28 * nv)) * k.x + k.y;
    reflected += around * (f0 * (k.z - 1.04 * k2) + (k.w + 1.04 * k2));

    float3 lit = texel * (1.0 - 0.85 * metal) + reflected * gloss * shine;
    return saturate(lerp(lit, albedo, 1.0 - map.a));
}
// End of shading.
@end

fragment FragOut fragmentShader(
    ProjectedVertex stageIn [[stage_in]],
    constant FrameUniforms &frameUniforms [[buffer(0)]],
    constant DrawUniforms &drawUniforms [[buffer(1)]]
@if(o_textures[0])
    , texture2d<float> uTex0 [[texture(0)]], sampler uTex0Smplr [[sampler(0)]]
@end
@if(o_textures[1])
    , texture2d<float> uTex1 [[texture(1)]], sampler uTex1Smplr [[sampler(1)]]
@end
@if(o_masks[0])
    , texture2d<float> uTexMask0 [[texture(2)]]
@end
@if(o_masks[1])
    , texture2d<float> uTexMask1 [[texture(3)]]
@end
@if(o_blend[0])
    , texture2d<float> uTexBlend0 [[texture(4)]]
@end
@if(o_blend[1])
    , texture2d<float> uTexBlend1 [[texture(5)]]
@end
@if(o_normals)
    @if(o_textures[0])
        // Tangent-space normal map paired with texture 0 (a flat 1x1 map when it has none).
        , texture2d<float> uTexNormal0 [[texture(6)]], sampler uTexNormal0Smplr [[sampler(6)]]
        , texture2d<float> uTexMaterial0 [[texture(7)]], sampler uTexMaterial0Smplr [[sampler(7)]] // see materialShine
    @end
@end
) {
    ProjectedVertex in = stageIn;
    @for(i in 0..2)
        @if(o_textures[i])
            @{s = o_clamp[i][0]}
            @{t = o_clamp[i][1]}
            float2 texSize@{i} = float2(uTex@{i}.get_width(), uTex@{i}.get_height());
            @if(!s && !t)
                float2 vTexCoordAdj@{i} = in.texCoord@{i};
            @else
                @if(s && t)
                    float2 vTexCoordAdj@{i} = fast::clamp(in.texCoord@{i}, float2(0.5) / texSize@{i}, float2(in.texClampS@{i}, in.texClampT@{i}));
                @elseif(s)
                    float2 vTexCoordAdj@{i} = float2(fast::clamp(in.texCoord@{i}.x, 0.5 / texSize@{i}.x, in.texClampS@{i}), in.texCoord@{i}.y);
                @else
                    float2 vTexCoordAdj@{i} = float2(in.texCoord@{i}.x, fast::clamp(in.texCoord@{i}.y, 0.5 / texSize@{i}.y, in.texClampT@{i}));
                @end
            @end

            float4 texVal@{i} = hookTexture2D(uTex@{i}, uTex@{i}Smplr, vTexCoordAdj@{i}, texSize@{i}, drawUniforms.textureFiltering[@{i}]);

            @if(o_masks[i])
                float2 maskSize@{i} = float2(uTexMask@{i}.get_width(), uTexMask@{i}.get_height());
                float4 maskVal@{i} = hookTexture2D(uTexMask@{i}, uTex@{i}Smplr, vTexCoordAdj@{i}, maskSize@{i}, drawUniforms.textureFiltering[@{i}]);
                @if(o_blend[i])
                    float4 blendVal@{i} = hookTexture2D(uTexBlend@{i}, uTex@{i}Smplr, vTexCoordAdj@{i}, texSize@{i}, drawUniforms.textureFiltering[@{i}]);
                @else
                    float4 blendVal@{i} = float4(0, 0, 0, 0);
                @end

                texVal@{i} = mix(texVal@{i}, blendVal@{i}, maskVal@{i}.w);
            @end
        @end
    @end
    
    @if(o_normals)
        // Relight the vertex colour before the combiner uses it.
        @if(o_textures[0])
            float3 bumpN = uTexNormal0.sample(uTexNormal0Smplr, vTexCoordAdj0).xyz * 2.0 - 1.0;
            float2 bumpSize = float2(float(uTexNormal0.get_width()), float(uTexNormal0.get_height()));
            float bumpDetail = celDetail(fwidth(in.texCoord0), bumpSize);
            if (in.view.w > 0.0) {
                float4 tap = celTaps(vTexCoordAdj0, bumpSize);
                float2 tapWeight = celTapWeight(vTexCoordAdj0, bumpSize);
                bumpN = mix(mix(uTexNormal0.sample(uTexNormal0Smplr, tap.xy, level(0.0)).xyz,
                                uTexNormal0.sample(uTexNormal0Smplr, tap.zy, level(0.0)).xyz, tapWeight.x),
                            mix(uTexNormal0.sample(uTexNormal0Smplr, tap.xw, level(0.0)).xyz,
                                uTexNormal0.sample(uTexNormal0Smplr, tap.zw, level(0.0)).xyz, tapWeight.x),
                            tapWeight.y) * 2.0 - 1.0;
                bumpN.xy *= bumpDetail;
            }
            bumpN = normalize(bumpN);
            float strokes = celStrokes(in.texCoord0, length(fwidth(in.texCoord0)));
            float4 materialMap = uTexMaterial0.sample(uTexMaterial0Smplr, vTexCoordAdj0);
        @else
            float3 bumpN = float3(0.0, 0.0, 1.0);
            float strokes = 0.5;
            float4 materialMap = float4(1.0, 1.0, 0.0, 1.0);
        @end
        float3 vertexShade = float3(1.0);
        @for(i in 0..o_inputs)
            if (abs(abs(in.view.w) - float(@{i + 1})) < 0.5) vertexShade = in.input@{i + 1}.xyz;
        @end
        Relit relit = celShade(vertexShade, bumpN, in.view.xyz, in.lightA, in.lightB, in.colA, in.colB, strokes,
                               frameUniforms.shading[0], frameUniforms.shading[1].x);
        float3 ambientLight = vertexShade;
        if (in.view.w <= 0.0) {
            ambientLight = max(vertexShade - in.colA * max(in.lightA.z, 0.0) - in.colB * max(in.lightB.z, 0.0), float3(0.0));
            // Not cel shaded: the vertex colour, plus the difference the normal map makes to both lights.
            relit.shade = saturate(vertexShade
                + in.colA * (max(dot(bumpN, in.lightA), 0.0) - max(in.lightA.z, 0.0))
                + in.colB * (max(dot(bumpN, in.lightB), 0.0) - max(in.lightB.z, 0.0)));
            relit.glow = float3(0.0);
        }
        relit.shade = max(relit.shade - ambientLight * (1.0 - materialMap.x), float3(0.0));
        relit.glow *= 1.0 - materialMap.z;
        @for(i in 0..o_inputs)
            if (abs(abs(in.view.w) - float(@{i + 1})) < 0.5) in.input@{i + 1}.xyz = relit.shade;
        @end
    @end

    @if(o_alpha)
        float4 texel;
    @else
        float3 texel;
    @end

    @if(o_2cyc)
        @{f_range = 2}
    @else
        @{f_range = 1}
    @end

    @for(c in 0..f_range)
        @if(c == 1)
            @if(o_alpha)
                @if(o_c[c][1][2] == SHADER_COMBINED)
                    texel.w = WRAP(texel.w, -1.01, 1.01);
                @else
                    texel.w = WRAP(texel.w, -0.51, 1.51);
                @end
            @end

            @if(o_c[c][0][2] == SHADER_COMBINED)
                texel.xyz = WRAP(texel.xyz, -1.01, 1.01);
            @else
                texel.xyz = WRAP(texel.xyz, -0.51, 1.51);
            @end
        @end

        @if(!o_color_alpha_same[c] && o_alpha)
            texel = float4(@{
            append_formula(o_c[c], o_do_single[c][0],
                           o_do_multiply[c][0], o_do_mix[c][0], false, false, true, c == 0)
            }, @{append_formula(o_c[c], o_do_single[c][1],
                           o_do_multiply[c][1], o_do_mix[c][1], true, true, true, c == 0)
            });
        @else
            texel = @{append_formula(o_c[c], o_do_single[c][0],
                           o_do_multiply[c][0], o_do_mix[c][0], o_alpha, false,
                           o_alpha, c == 0)};
        @end
    @end

    @if(o_texture_edge && o_alpha)
        if (texel.w > 0.19) texel.w = 1.0; else discard_fragment();
    @end

    texel = WRAP(texel, -0.51, 1.51);
    texel = clamp(texel, 0.0, 1.0);
    // TODO discard if alpha is 0?

    @if(o_normals)
        if (dot(in.view.xyz, in.view.xyz) > 0.0001 && any(materialMap != float4(1.0, 1.0, 0.0, 1.0))) {
            texel.xyz = materialColor(texel.xyz, relit.shade, ambientLight, bumpN, in.view.xyz, in.lightA, in.lightB,
                                      in.colA, in.colB, materialMap, frameUniforms.shading[1].y,
                                      in.view.w > 0.0 ? 1.0 : 0.0);
        }
        texel.xyz = saturate(texel.xyz + relit.glow);
    @end

    @if(o_fog)
        @if(o_alpha)
            texel = float4(mix(texel.xyz, in.fog.xyz, in.fog.w), texel.w);
        @else
            texel = mix(texel, in.fog.xyz, in.fog.w);
        @end
    @end

    @if(o_grayscale)
        float intensity = (texel.x + texel.y + texel.z) / 3.0;
        float3 new_texel = in.grayscale.xyz * intensity;
        texel.xyz = mix(texel.xyz, new_texel, in.grayscale.w);
    @end

    @if(o_alpha && o_noise)
        float2 coords = in.position.xy * frameUniforms.noiseScale;
        texel.w *= round(saturate(random(float3(floor(coords), float(frameUniforms.frameCount))) + texel.w - 0.5));
    @end

    FragOut out;
    @if(o_alpha)
        @if(o_alpha_threshold)
            if (texel.w < 8.0 / 256.0) discard_fragment();
        @end
        @if(o_invisible)
            texel.w = 0.0;
        @end
        out.color = texel;
    @else
        out.color = float4(texel, 1.0);
    @end
    @if(o_prim_depth)
        out.depth = drawUniforms.prim_depth;
    @end
    return out;
}