@prism(type='fragment', name='Fast3D Fragment Shader', version='1.0.0', description='Ported shader to prism', author='Emill & Prism Team')

@{GLSL_VERSION}

@if(VERTEX_SHADER)
    @{attr} vec4 aVtxPos;

    @for(i in 0..2)
        @if(o_textures[i])
            @{attr} vec2 aTexCoord@{i};
            @{out} vec2 vTexCoord@{i};
            @{update_floats(2)}
            @for(j in 0..2)
                @if(o_clamp[i][j])
                    @if(j == 0)
                        @{attr} float aTexClampS@{i};
                        @{out} float vTexClampS@{i};
                    @else
                        @{attr} float aTexClampT@{i};
                        @{out} float vTexClampT@{i};
                    @end
                    @{update_floats(1)}
                @end
            @end
        @end
    @end

    @if(o_fog)
        @{attr} vec4 aFog;
        @{out} vec4 vFog;
        @{update_floats(4)}
    @end

    @if(o_grayscale)
        @{attr} vec4 aGrayscaleColor;
        @{out} vec4 vGrayscaleColor;
        @{update_floats(4)}
    @end

    @for(i in 0..o_inputs)
        @if(o_alpha)
            @{attr} vec4 aInput@{i + 1};
            @{out} vec4 vInput@{i + 1};
            @{update_floats(4)}
        @else
            @{attr} vec3 aInput@{i + 1};
            @{out} vec3 vInput@{i + 1};
            @{update_floats(3)}
        @end
    @end

    @if(o_normals)
        // Tangent space: towards the eye ; w: which input is the lit vertex colour, negative when not cel shaded.
        @{attr} vec4 aView;
        @{out} vec4 vView;
        @{update_floats(4)}
        @{attr} vec3 aLightA;
        @{out} vec3 vLightA;
        @{update_floats(3)}
        @{attr} vec3 aLightB;
        @{out} vec3 vLightB;
        @{update_floats(3)}
        @{attr} vec3 aColA;
        @{out} vec3 vColA;
        @{update_floats(3)}
        @{attr} vec3 aColB;
        @{out} vec3 vColB;
        @{update_floats(3)}
    @end

    void main() {
        @for(i in 0..2)
            @if(o_textures[i])
                vTexCoord@{i} = aTexCoord@{i};
                @for(j in 0..2)
                    @if(o_clamp[i][j])
                        @if(j == 0)
                            vTexClampS@{i} = aTexClampS@{i};
                        @else
                            vTexClampT@{i} = aTexClampT@{i};
                        @end
                    @end
                @end
            @end
        @end
        @if(o_fog)
            vFog = aFog;
        @end
        @if(o_grayscale)
            vGrayscaleColor = aGrayscaleColor;
        @end
        @for(i in 0..o_inputs)
            vInput@{i + 1} = aInput@{i + 1};
        @end
        @if(o_normals)
            vView = aView;
            vLightA = aLightA;
            vLightB = aLightB;
            vColA = aColA;
            vColB = aColB;
        @end
        gl_Position = aVtxPos;
        @if(opengles)
            gl_Position.z *= 0.3f;
        @end
    }
@else
    @if(core_opengl || opengles)
    out vec4 vOutColor;
    @end

    @for(i in 0..2)
        @if(o_textures[i])
            @{attr} vec2 vTexCoord@{i};
            @for(j in 0..2)
                @if(o_clamp[i][j])
                    @if(j == 0)
                        @{attr} float vTexClampS@{i};
                    @else
                        @{attr} float vTexClampT@{i};
                    @end
                @end
            @end
        @end
    @end

    @if(o_fog) @{attr} vec4 vFog;
    @if(o_grayscale) @{attr} vec4 vGrayscaleColor;

    @for(i in 0..o_inputs)
        @if(o_alpha)
            @{attr} vec4 vInput@{i + 1};
        @else
            @{attr} vec3 vInput@{i + 1};
        @end
    @end

    @if(o_normals)
        @{attr} vec4 vView;
        @{attr} vec3 vLightA;
        @{attr} vec3 vLightB;
        @{attr} vec3 vColA;
        @{attr} vec3 vColB;
    @end

    @if(o_textures[0]) uniform sampler2D uTex0;
    @if(o_textures[1]) uniform sampler2D uTex1;
    @if(o_normals)
        uniform vec4 uShading[2];
        @if(o_textures[0])
            uniform sampler2D uTexNormal0;
            uniform sampler2D uTexMaterial0; // see materialShine
            uniform sampler2D uTexEmission0;
            uniform float uNormalStrength;
        @end
    @end

    @if(o_masks[0]) uniform sampler2D uTexMask0;
    @if(o_masks[1]) uniform sampler2D uTexMask1;

    @if(o_blend[0]) uniform sampler2D uTexBlend0;
    @if(o_blend[1]) uniform sampler2D uTexBlend1;

    uniform int frame_count;
    uniform vec4 uView; // artist view (fast/Shading.h), the picture's width and height, 1 or -1 when it is upside down
    uniform float noise_scale;

    @if(o_prim_depth)
    uniform float prim_depth;
    @end

    uniform int texture_width[2];
    uniform int texture_height[2];
    uniform int texture_filtering[2];

    #define TEX_OFFSET(off) @{texture}(tex, texCoord - off / texSize)
    #define WRAP(x, low, high) mod((x)-(low), (high)-(low)) + (low)

    float random(in vec3 value) {
        float random = dot(sin(value), vec3(12.9898, 78.233, 37.719));
        return fract(sin(random) * 143758.5453);
    }

    vec4 fromLinear(vec4 linearRGB){
        bvec3 cutoff = lessThan(linearRGB.rgb, vec3(0.0031308));
        vec3 higher = vec3(1.055)*pow(linearRGB.rgb, vec3(1.0/2.4)) - vec3(0.055);
        vec3 lower = linearRGB.rgb * vec3(12.92);
        return vec4(mix(higher, lower, cutoff), linearRGB.a);
    }

    vec4 filter3point(in sampler2D tex, in vec2 texCoord, in vec2 texSize) {
        vec2 offset = fract(texCoord*texSize - vec2(0.5));
        offset -= step(1.0, offset.x + offset.y);
        vec4 c0 = TEX_OFFSET(offset);
        vec4 c1 = TEX_OFFSET(vec2(offset.x - sign(offset.x), offset.y));
        vec4 c2 = TEX_OFFSET(vec2(offset.x, offset.y - sign(offset.y)));
        return c0 + abs(offset.x)*(c1-c0) + abs(offset.y)*(c2-c0);
    }

    vec4 hookTexture2D(in int id, sampler2D tex, in vec2 uv, in vec2 texSize) {
    @if(o_three_point_filtering)
        if(texture_filtering[id] == @{FILTER_THREE_POINT}) {
            return filter3point(tex, uv, texSize);
        }
    @end
        return @{texture}(tex, uv);
    }

    #define TEX_SIZE(tex) vec2(texture_width[tex], texture_height[tex])

    @if(o_normals)
        #define float2 vec2
        #define float3 vec3
        #define float4 vec4
        #define lerp mix
        #define frac fract
        #define saturate(x) clamp(x, 0.0, 1.0)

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

    void main() {
        @for(i in 0..2)
            @if(o_textures[i])
                @{s = o_clamp[i][0]}
                @{t = o_clamp[i][1]}

                vec2 texSize@{i} = TEX_SIZE(@{i});

                @if(!s && !t)
                    vec2 vTexCoordAdj@{i} = vTexCoord@{i};
                @else
                    @if(s && t)
                        vec2 vTexCoordAdj@{i} = clamp(vTexCoord@{i}, 0.5 / texSize@{i}, vec2(vTexClampS@{i}, vTexClampT@{i}));
                    @elseif(s)
                        vec2 vTexCoordAdj@{i} = vec2(clamp(vTexCoord@{i}.s, 0.5 / texSize@{i}.s, vTexClampS@{i}), vTexCoord@{i}.t);
                    @else
                        vec2 vTexCoordAdj@{i} = vec2(vTexCoord@{i}.s, clamp(vTexCoord@{i}.t, 0.5 / texSize@{i}.t, vTexClampT@{i}));
                    @end
                @end

                vec4 texVal@{i} = hookTexture2D(@{i}, uTex@{i}, vTexCoordAdj@{i}, texSize@{i});

                @if(o_masks[i])
                    @if(opengles) 
                        vec2 maskSize@{i} = vec2(textureSize(uTexMask@{i}, 0));
                    @else 
                        vec2 maskSize@{i} = textureSize(uTexMask@{i}, 0);
                    @end

                    vec4 maskVal@{i} = hookTexture2D(@{i}, uTexMask@{i}, vTexCoordAdj@{i}, maskSize@{i});

                    @if(o_blend[i])
                        vec4 blendVal@{i} = hookTexture2D(@{i}, uTexBlend@{i}, vTexCoordAdj@{i}, texSize@{i});
                    @else
                        vec4 blendVal@{i} = vec4(0, 0, 0, 0);
                    @end

                    texVal@{i} = mix(texVal@{i}, blendVal@{i}, maskVal@{i}.a);
                @end
                if (uView.x > 2.5) texVal@{i}.rgb = vec3(0.72); // lighting only: every texture a plain grey
            @end
        @end

        @if(o_normals)
            // Relight the vertex colour before the combiner uses it.
            @if(o_textures[0])
                vec3 bumpN = texture(uTexNormal0, vTexCoordAdj0).rgb * 2.0 - 1.0;
                vec2 bumpSize = vec2(textureSize(uTexNormal0, 0));
                float bumpDetail = celDetail(fwidth(vTexCoord0), bumpSize);
                if (vView.w > 0.0) {
                    vec4 tap = celTaps(vTexCoordAdj0, bumpSize);
                    vec2 tapWeight = celTapWeight(vTexCoordAdj0, bumpSize);
                    bumpN = mix(mix(texture(uTexNormal0, tap.xy).rgb, texture(uTexNormal0, tap.zy).rgb, tapWeight.x),
                                mix(texture(uTexNormal0, tap.xw).rgb, texture(uTexNormal0, tap.zw).rgb, tapWeight.x),
                                tapWeight.y) * 2.0 - 1.0;
                    bumpN.xy *= bumpDetail;
                }
                bumpN.xy *= uNormalStrength;
                bumpN = normalize(bumpN);
                vec4 materialMap = texture(uTexMaterial0, vTexCoordAdj0);
            @else
                vec3 bumpN = vec3(0.0, 0.0, 1.0);
                vec4 materialMap = vec4(1.0, 1.0, 0.0, 1.0);
            @end
            vec3 vertexShade = vec3(1.0);
            @for(i in 0..o_inputs)
                @if(o_alpha)
                    vec4 cInput@{i + 1} = vInput@{i + 1};
                @else
                    vec3 cInput@{i + 1} = vInput@{i + 1};
                @end
                if (abs(abs(vView.w) - float(@{i + 1})) < 0.5) vertexShade = vInput@{i + 1}.rgb;
            @end
            Relit relit = celShade(vertexShade, bumpN, vView.xyz, vLightA, vLightB, vColA, vColB,
                                   uShading[0]);
            vec3 ambientLight = vertexShade;
            if (vView.w <= 0.0) {
                ambientLight = max(vertexShade - vColA * max(vLightA.z, 0.0) - vColB * max(vLightB.z, 0.0), 0.0);
                // Not cel shaded: the vertex colour, plus the difference the normal map makes to both lights.
                relit.shade = clamp(vertexShade + vColA * (max(dot(bumpN, vLightA), 0.0) - max(vLightA.z, 0.0))
                                                + vColB * (max(dot(bumpN, vLightB), 0.0) - max(vLightB.z, 0.0)), 0.0, 1.0);
                relit.glow = vec3(0.0);
                bool mainIsA = dot(vColA - vColB, vec3(0.299, 0.587, 0.114)) >= 0.0;
                relit.even = clamp(ambientLight + (mainIsA ? vColA : vColB) * uShading[1].w, 0.0, 1.0);
            }
            relit.shade = max(relit.shade - ambientLight * (1.0 - materialMap.r), 0.0);
            if (abs(abs(vView.w) - floor(abs(vView.w) + 0.5)) > 0.1) relit.glow *= 0.0; // not for scenery
            relit.glow *= 1.0 - materialMap.b;
            relit.even = max(relit.even - ambientLight * (1.0 - materialMap.r), vec3(0.0, 0.0, 0.0));
            @for(i in 0..o_inputs)
                if (abs(abs(vView.w) - float(@{i + 1})) < 0.5) cInput@{i + 1}.rgb = relit.shade;
                #define vInput@{i + 1} cInput@{i + 1}
            @end
        @end

        @if(o_alpha) 
            vec4 texel;
        @else 
            vec3 texel;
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
                texel = vec4(@{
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

        texel = WRAP(texel, -0.51, 1.51);
        texel = clamp(texel, 0.0, 1.0);
        // TODO discard if alpha is 0?

        @if(o_normals)
            vec3 even = texel.rgb * (relit.even / max(relit.shade, vec3(0.05, 0.05, 0.05)));
            if (dot(vView.xyz, vView.xyz) > 0.0001 && materialMap.rgb != vec3(1.0, 1.0, 0.0)) {
                texel.rgb = materialColor(texel.rgb, relit.shade, ambientLight, bumpN, vView.xyz, vLightA, vLightB, vColA,
                                          vColB, materialMap, uShading[1].y, vView.w > 0.0 ? 1.0 : 0.0);
            }
            texel.rgb = clamp(texel.rgb + relit.glow, 0.0, 1.0);
            @if(o_textures[0])
                vec3 emission = texture(uTexEmission0, vTexCoordAdj0).rgb;
                texel.rgb = addEmission(texel.rgb, emission);
            @end
        @end

        @if(o_fog)
            @if(o_normals) even = mix(even, vFog.rgb, vFog.a);
            @if(o_alpha)
                texel = vec4(mix(texel.rgb, vFog.rgb, vFog.a), texel.a);
            @else
                texel = mix(texel, vFog.rgb, vFog.a);
            @end
        @end

        // Wireframe and normals: lines fade with distance; normals from the slope of the surface on screen,
        // coloured as in a normal map (facing you blue, up green, right red).
        if (uView.x > 0.5 && uView.x < 2.5) {
            float away = 1.0 / gl_FragCoord.w;
            vec3 viewColour = mix(vec3(0.85, 0.92, 1.0), vec3(0.32, 0.38, 0.62), smoothstep(300.0, 6000.0, away));
            if (uView.x > 1.5) {
                vec3 p = vec3((gl_FragCoord.xy - 0.5 * uView.yz) * (1.155 / uView.z) * away, away);
                p.y *= uView.w;
                vec3 n = normalize(cross(dFdx(p), dFdy(p)));
                if (dot(n, p) > 0.0) n = -n;
                viewColour = vec3(n.x, n.y, -n.z) * 0.5 + 0.5;
            }
            @if(o_alpha)
                texel = vec4(viewColour, 1.0);
            @else
                texel = viewColour;
            @end
        }

        @if(o_texture_edge && o_alpha)
            if (texel.a > 0.19) texel.a = 1.0; else discard;
        @end

        @if(o_alpha && o_noise)
            texel.a *= floor(clamp(random(vec3(floor(gl_FragCoord.xy * noise_scale), float(frame_count))) + texel.a, 0.0, 1.0));
        @end

        @if(o_grayscale)
            float intensity = (texel.r + texel.g + texel.b) / 3.0;
            vec3 new_texel = vGrayscaleColor.rgb * intensity;
            texel.rgb = mix(texel.rgb, new_texel, vGrayscaleColor.a);
        @end

        // In a solid pixel's alpha: how brightly it is lit, for the shadows Godlight casts (see shadowTint). 1 where
        // that isn't known, 0 for what glows by itself.
        float told = 1.0;
        @if(o_normals)
            if (uShading[1].z > 0.5 && dot(vView.xyz, vView.xyz) > 0.0001 &&
                dot(vColA + vColB, vec3(1.0, 1.0, 1.0)) > 0.0) {
                vec3 weights = vec3(0.299, 0.587, 0.114);
                float brightness = dot(texel.rgb, weights);
                told = clamp(sqrt(brightness / max(dot(even, weights), 0.004) * 0.5), 0.01, 1.0) * 254.0 / 255.0;
                @if(o_textures[0])
                    if (dot(emission, weights) > brightness * 0.5) told = 0.0;
                @end
            }
        @end
        @if(o_alpha)
            @if(o_alpha_threshold)
                if (texel.a < 8.0 / 256.0) discard;
            @end
            @if(o_invisible)
                texel.a = 0.0;
            @end
            @if(o_texture_edge && !o_noise && !o_invisible) texel.a = told;
            @{vOutColor} = texel;
        @else
            @{vOutColor} = vec4(texel, told);
        @end

        @if(srgb_mode)
            @{vOutColor} = fromLinear(@{vOutColor});
        @end

        @if(o_prim_depth)
            gl_FragDepth = prim_depth;
        @end
    }
@end