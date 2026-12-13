@prism(type='hlsl', name='Fast3D HLSL Shader', version='1.0.0', description='Ported shader to prism', author='Emill & Prism Team')

@if(o_root_signature)
    @if(o_textures[0])
        #define RS "RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT | DENY_VERTEX_SHADER_ROOT_ACCESS), CBV(b0, visibility = SHADER_VISIBILITY_PIXEL), DescriptorTable(SRV(t0), visibility = SHADER_VISIBILITY_PIXEL), DescriptorTable(Sampler(s0), visibility = SHADER_VISIBILITY_PIXEL)"
    @end
    @if(o_textures[1])
        #define RS "RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT | DENY_VERTEX_SHADER_ROOT_ACCESS), CBV(b0, visibility = SHADER_VISIBILITY_PIXEL), DescriptorTable(SRV(t1), visibility = SHADER_VISIBILITY_PIXEL), DescriptorTable(Sampler(s1), visibility = SHADER_VISIBILITY_PIXEL)"
    @end
@end

struct PSInput {
    float4 position : SV_POSITION;
@for(i in 0..2)
    @if(o_textures[i])
        float2 uv@{i} : TEXCOORD@{i};
        @{update_floats(2)}
        @for(j in 0..2)
            @if(o_clamp[i][j])
                @if(j == 0)
                    float texClampS@{i} : TEXCLAMPS@{i};
                @else
                    float texClampT@{i} : TEXCLAMPT@{i};
                @end
                @{update_floats(1)}
            @end
        @end
    @end
@end

@if(o_fog)
float4 fog : FOG;
@{update_floats(4)}
@end
@if(o_grayscale)
float4 grayscale : GRAYSCALE;
@{update_floats(4)}
@end

@for(i in 0..o_inputs)
    @if(o_alpha)
        float4 input@{i + 1} : INPUT@{i};
        @{update_floats(4)}
    @else
        float3 input@{i + 1} : INPUT@{i};
        @{update_floats(3)}
    @end
@end
@if(o_normals)
    // Tangent space: towards the eye ; w: which input is the lit vertex colour, negative when not cel shaded.
    float4 view : VIEWDIR;
    @{update_floats(4)}
    float3 lightA : LIGHTDIR0;
    @{update_floats(3)}
    float3 lightB : LIGHTDIR1;
    @{update_floats(3)}
    float3 colA : LIGHTCOL0;
    @{update_floats(3)}
    float3 colB : LIGHTCOL1;
    @{update_floats(3)}
@end
};

@if(o_textures[0]) 
    Texture2D g_texture0 : register(t0);
    SamplerState g_sampler0 : register(s0);
@end
@if(o_textures[1]) 
    Texture2D g_texture1 : register(t1);
    SamplerState g_sampler1 : register(s1);
@end

@if(o_masks[0]) Texture2D g_textureMask0 : register(t2);
@if(o_masks[1]) Texture2D g_textureMask1 : register(t3);

@if(o_blend[0]) Texture2D g_textureBlend0 : register(t4);
@if(o_blend[1]) Texture2D g_textureBlend1 : register(t5);

@if(o_normals)
    @if(o_textures[0])
        // Tangent-space normal map paired with texture 0 (a flat 1x1 map when it has none).
        Texture2D g_textureNormal0 : register(t6);
        SamplerState g_samplerNormal0 : register(s6);
        Texture2D g_textureMaterial0 : register(t7); // see materialShine
        SamplerState g_samplerMaterial0 : register(s7);
        Texture2D g_textureEmission0 : register(t8);
        SamplerState g_samplerEmission0 : register(s8);
        static const float kNormalStrength = 1.0;
    @end
@end

cbuffer PerFrameCB : register(b0) {
    uint noise_frame;
    float noise_scale;
    float2 _frame_pad;
    float4 shading[2];
}

float random(in float3 value) {
    float random = dot(value, float3(12.9898, 78.233, 37.719));
    return frac(sin(random) * 143758.5453);
}

// 3 point texture filtering
// Original author: ArthurCarvalho
// Based on GLSL implementation by twinaphex, mupen64plus-libretro project.

@if(o_three_point_filtering && (o_textures[0] || o_textures[1]))
cbuffer PerDrawCB : register(b1) {
    struct {
        uint width;
        uint height;
        bool linear_filtering;
    } textures[2];
}

#define TEX_OFFSET(tex, tSampler, texCoord, off, texSize) tex.Sample(tSampler, texCoord - off / texSize)

float4 tex2D3PointFilter(in Texture2D tex, in SamplerState tSampler, in float2 texCoord, in float2 texSize) {
    float2 offset = frac(texCoord * texSize - float2(0.5, 0.5));
    offset -= step(1.0, offset.x + offset.y);
    float4 c0 = TEX_OFFSET(tex, tSampler, texCoord, offset, texSize);
    float4 c1 = TEX_OFFSET(tex, tSampler, texCoord, float2(offset.x - sign(offset.x), offset.y), texSize);
    float4 c2 = TEX_OFFSET(tex, tSampler, texCoord, float2(offset.x, offset.y - sign(offset.y)), texSize);
    return c0 + abs(offset.x)*(c1-c0) + abs(offset.y)*(c2-c0);
}
@end

@if(o_prim_depth)
cbuffer PerPrimDepthCB : register(b2) {
    float prim_depth;
    float3 _pad; // pad to 16-byte cbuffer alignment
}
@end

PSInput VSMain(
    float4 position : POSITION
@for(i in 0..2)
    @if(o_textures[i])
        , float2 uv@{i} : TEXCOORD@{i}
    @end
    @for(j in 0..2)
        @if(o_clamp[i][j])
            @if(j == 0)
                , float texClampS@{i} : TEXCLAMPS@{i}
            @else
                , float texClampT@{i} : TEXCLAMPT@{i}
            @end
        @end
    @end
@end
@if(o_fog)
    , float4 fog : FOG
@end
@if(o_grayscale)
    , float4 grayscale : GRAYSCALE
@end
@for(i in 0..o_inputs)
    @if(o_alpha)
        , float4 input@{i + 1} : INPUT@{i}
    @else
        , float3 input@{i + 1} : INPUT@{i}
    @end
@end
@if(o_normals)
    , float4 view : VIEWDIR
    , float3 lightA : LIGHTDIR0
    , float3 lightB : LIGHTDIR1
    , float3 colA : LIGHTCOL0
    , float3 colB : LIGHTCOL1
@end
) {
    PSInput result;
    result.position = position;
    @for(i in 0..2)
        @if(o_textures[i])
            result.uv@{i} = uv@{i};
            @for(j in 0..2)
                @if(o_clamp[i][j])
                    @if(j == 0)
                        result.texClampS@{i} = texClampS@{i};
                    @else
                        result.texClampT@{i} = texClampT@{i};
                    @end
                @end
            @end
        @end
    @end

    @if(o_fog)
        result.fog = fog;
    @end

    @if(o_grayscale)
        result.grayscale = grayscale;
    @end

    @for(i in 0..o_inputs)
        @if(o_alpha)
            result.input@{i + 1} = input@{i + 1};
        @else
            result.input@{i + 1} = float4(input@{i + 1}, 1.0);
        @end
    @end

    @if(o_normals)
        result.view = view;
        result.lightA = lightA;
        result.lightB = lightB;
        result.colA = colA;
        result.colB = colB;
    @end

    return result;
}

@if(o_root_signature)
    [RootSignature(RS)]
@end

@if(srgb_mode)
    float4 fromLinear(float4 linearRGB){
        bool3 cutoff = linearRGB.rgb < float3(0.0031308, 0.0031308, 0.0031308);
        float3 higher = 1.055 * pow(linearRGB.rgb, float3(1.0 / 2.4, 1.0 / 2.4, 1.0 / 2.4)) - float3(0.055, 0.055, 0.055);
        float3 lower = linearRGB.rgb * float3(12.92, 12.92, 12.92);
        return float4(lerp(higher, lower, cutoff), linearRGB.a);
    }
@end

#define MOD(x, y) ((x) - (y) * floor((x)/(y)))
#define WRAP(x, low, high) MOD((x)-(low), (high)-(low)) + (low)

struct PSOutput {
    float4 color : SV_TARGET;
    @if(o_prim_depth)
    float depth : SV_Depth;
    @end
};

@if(o_normals)
// Cel shading: every light falls in one flat band: fully lit up to a hard edge, then shadow.
// Up to the end of shading is the same text in the OpenGL, DirectX and Metal shaders.
struct Relit {
    float3 shade; // replaces the vertex colour's light
    float3 glow;  // added to the finished colour
    float3 even;  // the light with nothing turned away from the main one
};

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
Relit celShade(float3 base, float3 n, float3 view, float3 la, float3 lb, float3 ca, float3 cb, float4 p) {
    float3 v = celUnit(view);
    float lumA = dot(ca, float3(0.299, 0.587, 0.114));
    float lumB = dot(cb, float3(0.299, 0.587, 0.114));
    float share = lumA / max(lumA + lumB, 0.0001);
    // Only the stronger light draws a shadow edge. The game's sun and moon shine from opposite sides, so two edges
    // would leave a dark or bright line between them. The weaker light fills the shadow, fully when both are
    // equally strong, so the edge is gone by the time it changes sides at dawn and dusk.
    float contrast = smoothstep(0.02, 0.5, abs(2.0 * share - 1.0));
    float keyA = smoothstep(0.49, 0.51, share);
    // Dim light, such as the moon's, draws a gentler edge.
    float strong = smoothstep(0.4, 0.8, max(lumA, lumB));
    float wide = p.y + 0.16 * (1.0 - strong);
    float level = lerp(0.7, 0.9, strong);
    float dA = dot(n, celUnit(la));
    float dB = dot(n, celUnit(lb));
    float softA = wide + 0.75 * fwidth(dA);
    float softB = wide + 0.75 * fwidth(dB);
    float bandA = smoothstep(p.x - softA, p.x + softA, dA) * saturate(lumA * 1000.0);
    float bandB = smoothstep(p.x - softB, p.x + softB, dB) * saturate(lumB * 1000.0);
    float lit = lerp(bandB, bandA, keyA);
    float fill = lerp(0.9, 0.45, contrast);

    // Rim light: from behind, it draws a bright line along the edges it reaches around.
    float facing = 1.0 - abs(dot(n, v));
    float facingWidth = fwidth(facing) + 0.01;
    float outline = smoothstep(0.7 - facingWidth, 0.7 + facingWidth, facing);

    Relit r;
    float3 shadeA = lerp(cb * fill, ca * level, bandA);
    float3 shadeB = lerp(ca * fill, cb * level, bandB);
    r.shade = saturate(base * (1.0 - p.z * contrast * lerp(0.4, 1.0, strong) * (1.0 - lit)) + lerp(shadeB, shadeA, keyA));
    float reach = smoothstep(-0.1, 0.2, lerp(dB, dA, keyA));
    float behind = 1.0 - smoothstep(-0.35, 0.35, dot(v, celUnit(lerp(lb, la, keyA))));
    r.glow = lerp(cb, ca, keyA) * reach * behind * contrast * p.w * outline;
    r.even = saturate(base + lerp(cb, ca, keyA) * level);
    return r;
}
// Material maps: red occlusion, green roughness, blue metal.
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

    return saturate(texel * (1.0 - 0.85 * metal) + reflected * gloss * shine);
}

// Emission maps: light a surface gives off by itself. Adds it the way light adds up, without washing colours out.
float3 addEmission(float3 color, float3 emission) {
    return dot(emission, emission) > 0.0 ? saturate(sqrt(color * color + emission * emission)) : color;
}
// End of shading.
@end

PSOutput PSMain(PSInput input, float4 screenSpace : SV_Position) {
    @for(i in 0..2)
        @if(o_textures[i])
            float2 tc@{i} = input.uv@{i};
            @{s = o_clamp[i][0]}
            @{t = o_clamp[i][1]}
            @if(s || t)
                int2 texSize@{i};
                g_texture@{i}.GetDimensions(texSize@{i}.x, texSize@{i}.y);
                @if(s && t)
                    tc@{i} = clamp(tc@{i}, 0.5 / texSize@{i}, float2(input.texClampS@{i}, input.texClampT@{i}));
                @elseif(s)
                    tc@{i} = float2(clamp(tc@{i}.x, 0.5 / texSize@{i}.x, input.texClampS@{i}), tc@{i}.y);
                @else
                    tc@{i} = float2(tc@{i}.x, clamp(tc@{i}.y, 0.5 / texSize@{i}.y, input.texClampT@{i}));
                @end
            @end

            @if(o_three_point_filtering)
                float4 texVal@{i};
                if (textures[@{i}].linear_filtering) {
                    @if(o_masks[i])
                        texVal@{i} = tex2D3PointFilter(g_texture@{i}, g_sampler@{i}, tc@{i}, float2(textures[@{i}].width, textures[@{i}].height));
                        float2 maskSize@{i};
                        g_textureMask@{i}.GetDimensions(maskSize@{i}.x, maskSize@{i}.y);
                        float4 maskVal@{i} = tex2D3PointFilter(g_textureMask@{i}, g_sampler@{i}, tc@{i}, maskSize@{i});
                        @if(o_blend[i])
                            float4 blendVal@{i} = tex2D3PointFilter(g_textureBlend@{i}, g_sampler@{i}, tc@{i}, float2(textures[@{i}].width, textures[@{i}].height));
                        @else
                            float4 blendVal@{i} = float4(0, 0, 0, 0);
                        @end

                        texVal@{i} = lerp(texVal@{i}, blendVal@{i}, maskVal@{i}.a);
                    @else
                        texVal@{i} = tex2D3PointFilter(g_texture@{i}, g_sampler@{i}, tc@{i}, float2(textures[@{i}].width, textures[@{i}].height));
                    @end
                } else {
                    texVal@{i} = g_texture@{i}.Sample(g_sampler@{i}, tc@{i});
                    @if(o_masks[i])
                        @if(o_blend[i])
                            float4 blendVal@{i} = g_textureBlend@{i}.Sample(g_sampler@{i}, tc@{i});
                        @else
                            float4 blendVal@{i} = float4(0, 0, 0, 0);
                        @end
                        texVal@{i} = lerp(texVal@{i}, blendVal@{i}, g_textureMask@{i}.Sample(g_sampler@{i}, tc@{i}).a);
                    @end
                }
            @else
                float4 texVal@{i} = g_texture@{i}.Sample(g_sampler@{i}, tc@{i});
                @if(o_masks[i])
                    @if(o_blend[i])
                        float4 blendVal@{i} = g_textureBlend@{i}.Sample(g_sampler@{i}, tc@{i});
                    @else
                        float4 blendVal@{i} = float4(0, 0, 0, 0);
                    @end
                    texVal@{i} = lerp(texVal@{i}, blendVal@{i}, g_textureMask@{i}.Sample(g_sampler@{i}, tc@{i}).a);
                @end
            @end
        @end
    @end

    @if(o_normals)
        // Relight the vertex colour before the combiner uses it.
        @if(o_textures[0])
            float3 bumpN = g_textureNormal0.Sample(g_samplerNormal0, tc0).rgb * 2.0 - 1.0;
            float2 bumpSize;
            g_textureNormal0.GetDimensions(bumpSize.x, bumpSize.y);
            float bumpDetail = celDetail(fwidth(input.uv0), bumpSize);
            if (input.view.w > 0.0) {
                float4 tap = celTaps(tc0, bumpSize);
                float2 tapWeight = celTapWeight(tc0, bumpSize);
                bumpN = lerp(lerp(g_textureNormal0.SampleLevel(g_samplerNormal0, tap.xy, 0.0).rgb,
                                  g_textureNormal0.SampleLevel(g_samplerNormal0, tap.zy, 0.0).rgb, tapWeight.x),
                             lerp(g_textureNormal0.SampleLevel(g_samplerNormal0, tap.xw, 0.0).rgb,
                                  g_textureNormal0.SampleLevel(g_samplerNormal0, tap.zw, 0.0).rgb, tapWeight.x),
                             tapWeight.y) * 2.0 - 1.0;
                bumpN.xy *= bumpDetail;
            }
            bumpN.xy *= kNormalStrength;
            bumpN = normalize(bumpN);
            float4 materialMap = g_textureMaterial0.Sample(g_samplerMaterial0, tc0);
        @else
            float3 bumpN = float3(0.0, 0.0, 1.0);
            float4 materialMap = float4(1.0, 1.0, 0.0, 1.0);
        @end
        float3 vertexShade = float3(1.0, 1.0, 1.0);
        @for(i in 0..o_inputs)
            if (abs(abs(input.view.w) - float(@{i + 1})) < 0.5) vertexShade = input.input@{i + 1}.rgb;
        @end
        Relit relit = celShade(vertexShade, bumpN, input.view.xyz, input.lightA, input.lightB, input.colA, input.colB,
                               shading[0]);
        float3 ambientLight = vertexShade;
        if (input.view.w <= 0.0) {
            ambientLight = max(vertexShade - input.colA * max(input.lightA.z, 0.0) - input.colB * max(input.lightB.z, 0.0), 0.0);
            // Not cel shaded: the vertex colour, plus the difference the normal map makes to both lights.
            relit.shade = saturate(vertexShade
                + input.colA * (max(dot(bumpN, input.lightA), 0.0) - max(input.lightA.z, 0.0))
                + input.colB * (max(dot(bumpN, input.lightB), 0.0) - max(input.lightB.z, 0.0)));
            relit.glow = float3(0.0, 0.0, 0.0);
            bool mainIsA = dot(input.colA - input.colB, float3(0.299, 0.587, 0.114)) >= 0.0;
            relit.even = clamp(ambientLight + (mainIsA ? input.colA : input.colB) * shading[1].w, 0.0, 1.0);
        }
        relit.shade = max(relit.shade - ambientLight * (1.0 - materialMap.r), 0.0);
        if (abs(abs(input.view.w) - floor(abs(input.view.w) + 0.5)) > 0.1) relit.glow *= 0.0; // not for scenery
        relit.glow *= 1.0 - materialMap.b;
        relit.even = max(relit.even - ambientLight * (1.0 - materialMap.r), float3(0.0, 0.0, 0.0));
        @for(i in 0..o_inputs)
            if (abs(abs(input.view.w) - float(@{i + 1})) < 0.5) input.input@{i + 1}.rgb = relit.shade;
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
                    texel.a = WRAP(texel.a, -1.01, 1.01);
                @else
                    texel.a = WRAP(texel.a, -0.51, 1.51);
                @end
            @end

            @if(o_c[c][0][2] == SHADER_COMBINED)
                texel.rgb = WRAP(texel.rgb, -1.01, 1.01);
            @else
                texel.rgb = WRAP(texel.rgb, -0.51, 1.51);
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
        if (texel.a > 0.19) texel.a = 1.0; else discard;
    @end

    texel = WRAP(texel, -0.51, 1.51);
    texel = clamp(texel, 0.0, 1.0);
    // TODO discard if alpha is 0?

    @if(o_normals)
        float3 even = texel.rgb * (relit.even / max(relit.shade, float3(0.05, 0.05, 0.05)));
        if (dot(input.view.xyz, input.view.xyz) > 0.0001 && any(materialMap.rgb != float3(1.0, 1.0, 0.0))) {
            texel.rgb = materialColor(texel.rgb, relit.shade, ambientLight, bumpN, input.view.xyz, input.lightA,
                                      input.lightB, input.colA, input.colB, materialMap, shading[1].y,
                                      input.view.w > 0.0 ? 1.0 : 0.0);
        }
        texel.rgb = saturate(texel.rgb + relit.glow);
        @if(o_textures[0])
            float3 emission = g_textureEmission0.Sample(g_samplerEmission0, tc0).rgb;
            texel.rgb = addEmission(texel.rgb, emission);
        @end
    @end
    @if(o_fog)
        @if(o_normals) even = lerp(even, input.fog.rgb, input.fog.a);
        @if(o_alpha)
            texel = float4(lerp(texel.rgb, input.fog.rgb, input.fog.a), texel.a);
        @else
            texel = lerp(texel, input.fog.rgb, input.fog.a);
        @end
    @end

    @if(o_grayscale)
        float intensity = (texel.r + texel.g + texel.b) / 3.0;
        float3 new_texel = input.grayscale.rgb * intensity;
        texel.rgb = lerp(texel.rgb, new_texel, input.grayscale.a);
    @end

    @if(o_alpha && o_noise)
        float2 coords = screenSpace.xy * noise_scale;
        texel.a *= round(saturate(random(float3(floor(coords), noise_frame)) + texel.a - 0.5));
    @end

    @if(o_alpha)
        @if(o_alpha_threshold)
            if (texel.a < 8.0 / 256.0) discard;
        @end
        @if(o_invisible)
            texel.a = 0.0;
        @end
    @end

    // In a solid pixel's alpha: how brightly it is lit, for the shadows Godlight casts (see shadowTint). 1 where
    // that isn't known, 0 for what glows by itself.
    float told = 1.0;
    @if(o_normals)
        if (shading[1].z > 0.5 && dot(input.view.xyz, input.view.xyz) > 0.0001 &&
            dot(input.colA + input.colB, float3(1.0, 1.0, 1.0)) > 0.0) {
            float3 weights = float3(0.299, 0.587, 0.114);
            float brightness = dot(texel.rgb, weights);
            told = clamp(sqrt(brightness / max(dot(even, weights), 0.004) * 0.5), 0.01, 1.0) * 254.0 / 255.0;
            @if(o_textures[0])
                if (dot(emission, weights) > brightness * 0.5) told = 0.0;
            @end
        }
    @end
    PSOutput output;
    @if(o_alpha)
        @if(o_texture_edge && !o_noise && !o_invisible) texel.a = told;
        @if(srgb_mode)
            output.color = fromLinear(texel);
        @else
            output.color = texel;
        @end
    @else
        @if(srgb_mode)
            output.color = fromLinear(float4(texel, told));
        @else
            output.color = float4(texel, told);
        @end
    @end
    @if(o_prim_depth)
        output.depth = prim_depth;
    @end
    return output;
}
