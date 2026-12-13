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
    @if(o_nodes)
        // World space: normal (w: which side the V direction is on), U direction and position.
        @{attr} vec4 aNodeN;
        @{out} vec4 vNodeN;
        @{update_floats(4)}
        @{attr} vec3 aNodeT;
        @{out} vec3 vNodeT;
        @{update_floats(3)}
        @{attr} vec3 aNodeP;
        @{out} vec3 vNodeP;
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
        @if(o_nodes)
            vNodeN = aNodeN;
            vNodeT = aNodeT;
            vNodeP = aNodeP;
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
    @if(o_nodes)
        @{attr} vec4 vNodeN;
        @{attr} vec3 vNodeT;
        @{attr} vec3 vNodeP;
        @for(i in 0..o_node_images)
            uniform sampler2D uNodeImage@{i};
            #define nodeImage@{i}(uv) @{texture}(uNodeImage@{i}, uv)
        @end
    @end

    @if(o_textures[0]) uniform sampler2D uTex0;
    @if(o_textures[1]) uniform sampler2D uTex1;
    @if(o_normals)
        uniform vec4 uShading[2];
        @if(o_textures[0])
            uniform sampler2D uTexNormal0;
            uniform sampler2D uTexMaterial0; // see materialShine
            uniform float uNormalStrength;
        @end
    @end

    @if(o_masks[0]) uniform sampler2D uTexMask0;
    @if(o_masks[1]) uniform sampler2D uTexMask1;

    @if(o_blend[0]) uniform sampler2D uTexBlend0;
    @if(o_blend[1]) uniform sampler2D uTexBlend1;

    uniform int frame_count;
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
        #define atan2(y, x) atan(y, x)
        #define ddx(x) dFdx(x)
        #define ddy(x) dFdy(x)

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
@if(o_nodes)
// Node materials: what a mod's Blender shader nodes need. The same text in the OpenGL, DirectX and Metal
// shaders. Colours are linear here, as in Blender, and directions use Blender's axes (Z up).
float ndMod(float a, float b) {
    return b == 0.0 ? 0.0 : a - b * floor(a / b + 0.000001);
}

float ndDiv(float a, float b) {
    return b == 0.0 ? 0.0 : a / b;
}

float ndPow(float a, float b) {
    if (a >= 0.0) return pow(max(a, 0.0000001), b);
    float whole = floor(b + 0.5);
    return abs(b - whole) > 0.0001 ? 0.0 : pow(-a, b) * (ndMod(whole, 2.0) > 0.5 ? -1.0 : 1.0);
}

float ndLum(float3 c) {
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

float3 ndLinear(float3 c) {
    float3 low = c / 12.92;
    float3 high = pow(max((c + 0.055) / 1.055, float3(0.0001, 0.0001, 0.0001)), float3(2.4, 2.4, 2.4));
    return lerp(low, high, step(float3(0.04045, 0.04045, 0.04045), c));
}

float3 ndGamma(float3 c) {
    float3 low = c * 12.92;
    float third = 1.0 / 2.4;
    float3 high = 1.055 * pow(max(c, float3(0.0001, 0.0001, 0.0001)), float3(third, third, third)) - 0.055;
    return saturate(lerp(low, high, step(float3(0.0031308, 0.0031308, 0.0031308), c)));
}

float3 ndToHsv(float3 c) {
    float high = max(c.x, max(c.y, c.z));
    float range = high - min(c.x, min(c.y, c.z));
    float h = 0.0;
    if (range > 0.0) {
        if (c.x >= high) h = (c.y - c.z) / range;
        else if (c.y >= high) h = 2.0 + (c.z - c.x) / range;
        else h = 4.0 + (c.x - c.y) / range;
    }
    return float3(frac(h / 6.0), high > 0.0 ? range / high : 0.0, high);
}

float3 ndFromHsv(float3 c) {
    float3 k = abs(frac(float3(c.x, c.x + 2.0 / 3.0, c.x + 1.0 / 3.0)) * 6.0 - 3.0) - 1.0;
    return c.z * lerp(float3(1.0, 1.0, 1.0), saturate(k), c.y);
}

float3 ndHueSat(float3 c, float hue, float sat, float value, float fac) {
    float3 hsv = ndToHsv(c);
    float3 made = ndFromHsv(float3(frac(hsv.x + hue + 0.5), saturate(hsv.y * sat), hsv.z * value));
    return lerp(c, max(made, float3(0.0, 0.0, 0.0)), fac);
}

float3 ndRotate(float3 v, float3 axis, float angle) {
    float3 a = celUnit(axis);
    float c = cos(angle);
    return v * c + cross(a, v) * sin(angle) + a * dot(a, v) * (1.0 - c);
}

float3 ndEuler(float3 v, float3 r) {
    float3 c = cos(r);
    float3 s = sin(r);
    v = float3(v.x, v.y * c.x - v.z * s.x, v.y * s.x + v.z * c.x);
    v = float3(v.x * c.y + v.z * s.y, v.y, v.z * c.y - v.x * s.y);
    return float3(v.x * c.z - v.y * s.z, v.x * s.z + v.y * c.z, v.z);
}

float3 ndEulerBack(float3 v, float3 r) {
    float3 c = cos(r);
    float3 s = sin(r);
    v = float3(v.x * c.z + v.y * s.z, v.y * c.z - v.x * s.z, v.z);
    v = float3(v.x * c.y - v.z * s.y, v.y, v.z * c.y + v.x * s.y);
    return float3(v.x, v.y * c.x + v.z * s.x, v.z * c.x - v.y * s.x);
}

// The rotation that turns this direction straight up.
float3 ndRotationUp(float3 v) {
    float a = atan2(v.y, v.z);
    return float3(a, -atan2(v.x, sqrt(v.y * v.y + v.z * v.z)), 0.0);
}

// How much a surface facing n mirrors, for this index of refraction.
float ndFresnel(float3 n, float3 toEye, float ior) {
    float c = abs(dot(n, toEye));
    float g = ior * ior - 1.0 + c * c;
    if (g <= 0.0) return 1.0;
    g = sqrt(g);
    float a = (g - c) / (g + c);
    float b = (c * (g + c) - 1.0) / (c * (g - c) + 1.0);
    return 0.5 * a * a * (1.0 + b * b);
}

float ndFacing(float3 n, float3 toEye, float blend) {
    float f = abs(dot(n, toEye));
    float b = clamp(blend, 0.0, 0.99999);
    if (b != 0.5) f = pow(max(f, 0.0000001), b < 0.5 ? 2.0 * b : 0.5 / (1.0 - b));
    return 1.0 - f;
}

// The game's light on a white surface facing n.
float3 ndLit(float3 n, float3 la, float3 lb, float3 ca, float3 cb, float3 ambient) {
    return ndLinear(saturate(ambient + ca * max(dot(n, la), 0.0) + cb * max(dot(n, lb), 0.0)));
}

float ndMapRange(float x, float a, float b, float c, float d) {
    return b == a ? 0.0 : c + (x - a) / (b - a) * (d - c);
}

// Noise made the way Blender makes it, so patterns match: Bob Jenkins's lookup3 hash for Perlin noise, and
// PCG for the points of Voronoi cells.
uint ndTurn(uint x, uint k) {
    return (x << k) | (x >> (32u - k));
}

uint ndFinal(uint a, uint b, uint c) {
    c ^= b; c -= ndTurn(b, 14u);
    a ^= c; a -= ndTurn(c, 11u);
    b ^= a; b -= ndTurn(a, 25u);
    c ^= b; c -= ndTurn(b, 16u);
    a ^= c; a -= ndTurn(c, 4u);
    b ^= a; b -= ndTurn(a, 14u);
    c ^= b; c -= ndTurn(b, 24u);
    return c;
}

uint ndHash(int x, int y, int z) {
    return ndFinal(uint(x) + 0xdeadbf08u, uint(y) + 0xdeadbf08u, uint(z) + 0xdeadbf08u);
}

uint ndHash2(int x, int y) {
    return ndFinal(uint(x) + 0xdeadbf04u, uint(y) + 0xdeadbf04u, 0xdeadbf04u);
}

uint ndHash4(int x, int y, int z, int w) {
    uint a = uint(x) + 0xdeadbf0cu;
    uint b = uint(y) + 0xdeadbf0cu;
    uint c = uint(z) + 0xdeadbf0cu;
    a -= c; a ^= ndTurn(c, 4u); c += b;
    b -= a; b ^= ndTurn(a, 6u); a += c;
    c -= b; c ^= ndTurn(b, 8u); b += a;
    a -= c; a ^= ndTurn(c, 16u); c += b;
    b -= a; b ^= ndTurn(a, 19u); a += c;
    c -= b; c ^= ndTurn(b, 4u); b += a;
    return ndFinal(a + uint(w), b, c);
}

float ndRandom(float3 p) {
    return float(ndHash(int(floor(p.x)), int(floor(p.y)), int(floor(p.z))) >> 8u) / 16777215.0;
}

float3 ndRandom3(float3 p) {
    return float3(ndRandom(p), ndRandom(p + float3(71.0, 0.0, 0.0)), ndRandom(p + float3(0.0, 113.0, 0.0)));
}

uint ndFold(uint x) {
    return x ^ uint(int(x) >> 16);
}

// A random point, 0..1 each way, for a whole-numbered cell.
float3 ndCell(float3 cell) {
    uint x = uint(int(cell.x)) * 1664525u + 1013904223u;
    uint y = uint(int(cell.y)) * 1664525u + 1013904223u;
    uint z = uint(int(cell.z)) * 1664525u + 1013904223u;
    x += y * z; y += z * x; z += x * y;
    x = ndFold(x); y = ndFold(y); z = ndFold(z);
    x += y * z; y += z * x; z += x * y;
    return float3(float(x & 0x7fffffffu), float(y & 0x7fffffffu), float(z & 0x7fffffffu)) / 2147483647.0;
}

float3 ndCellFlat(float3 cell) {
    uint x = uint(int(cell.x)) * 1664525u + 1013904223u;
    uint y = uint(int(cell.y)) * 1664525u + 1013904223u;
    x += y * 1664525u; y += x * 1664525u;
    x = ndFold(x); y = ndFold(y);
    x += y * 1664525u; y += x * 1664525u;
    return float3(float(x & 0x7fffffffu), float(y & 0x7fffffffu), 0.0) / 2147483647.0;
}

float ndSign(uint hash, uint bit, float x) {
    return (hash & bit) != 0u ? -x : x;
}

float ndGrad(uint hash, float3 p) {
    uint h = hash & 15u;
    float u = h < 8u ? p.x : p.y;
    float v = h < 4u ? p.y : (h == 12u || h == 14u) ? p.x : p.z;
    return ndSign(h, 1u, u) + ndSign(h, 2u, v);
}

float ndGrad2(uint hash, float x, float y) {
    uint h = hash & 7u;
    return ndSign(h, 1u, h < 4u ? x : y) + ndSign(h, 2u, 2.0 * (h < 4u ? y : x));
}

float ndGrad4(uint hash, float4 p) {
    uint h = hash & 31u;
    return ndSign(h, 1u, h < 24u ? p.x : p.y) + ndSign(h, 2u, h < 16u ? p.y : p.z) + ndSign(h, 4u, h < 8u ? p.z : p.w);
}

float ndFade(float t) {
    return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
}

float ndPerlin2(float2 p) {
    float2 whole = floor(p);
    int x = int(whole.x);
    int y = int(whole.y);
    float2 f = p - whole;
    float u = ndFade(f.x);
    return 0.6616 * lerp(lerp(ndGrad2(ndHash2(x, y), f.x, f.y), ndGrad2(ndHash2(x + 1, y), f.x - 1.0, f.y), u),
                         lerp(ndGrad2(ndHash2(x, y + 1), f.x, f.y - 1.0),
                              ndGrad2(ndHash2(x + 1, y + 1), f.x - 1.0, f.y - 1.0), u), ndFade(f.y));
}

float ndPerlin(float3 p) {
    float3 whole = floor(p);
    int x = int(whole.x);
    int y = int(whole.y);
    int z = int(whole.z);
    float3 f = p - whole;
    float3 t = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float low = lerp(lerp(ndGrad(ndHash(x, y, z), f), ndGrad(ndHash(x + 1, y, z), f - float3(1.0, 0.0, 0.0)), t.x),
                     lerp(ndGrad(ndHash(x, y + 1, z), f - float3(0.0, 1.0, 0.0)),
                          ndGrad(ndHash(x + 1, y + 1, z), f - float3(1.0, 1.0, 0.0)), t.x), t.y);
    float high = lerp(lerp(ndGrad(ndHash(x, y, z + 1), f - float3(0.0, 0.0, 1.0)),
                           ndGrad(ndHash(x + 1, y, z + 1), f - float3(1.0, 0.0, 1.0)), t.x),
                      lerp(ndGrad(ndHash(x, y + 1, z + 1), f - float3(0.0, 1.0, 1.0)),
                           ndGrad(ndHash(x + 1, y + 1, z + 1), f - float3(1.0, 1.0, 1.0)), t.x), t.y);
    return 0.982 * lerp(low, high, t.z);
}

float ndPerlin4(float4 p) {
    float4 whole = floor(p);
    float4 f = p - whole;
    float far = 0.0;
    float near = 0.0;
    for (int w = 0; w <= 1; w++) {
        float sides[2];
        for (int z = 0; z <= 1; z++) {
            float edges[2];
            for (int y = 0; y <= 1; y++) {
                float ends[2];
                for (int x = 0; x <= 1; x++) {
                    ends[x] = ndGrad4(ndHash4(int(whole.x) + x, int(whole.y) + y, int(whole.z) + z, int(whole.w) + w),
                                      f - float4(float(x), float(y), float(z), float(w)));
                }
                edges[y] = lerp(ends[0], ends[1], ndFade(f.x));
            }
            sides[z] = lerp(edges[0], edges[1], ndFade(f.y));
        }
        near = far;
        far = lerp(sides[0], sides[1], ndFade(f.z));
    }
    return 0.8344 * lerp(near, far, ndFade(f.w));
}

// Noise in 2, 3 or 4 dimensions.
float ndSpot(float4 p, float dimensions) {
    if (dimensions < 2.5) return ndPerlin2(p.xy);
    if (dimensions < 3.5) return ndPerlin(p.xyz);
    return ndPerlin4(p);
}

// Layers of noise: 0..1 when even is 1, else their plain sum.
float ndNoise(float4 p, float dimensions, float detail, float rough, float lacunarity, float even) {
    float size = 1.0;
    float strength = 1.0;
    float total = 0.0;
    float sum = 0.0;
    float d = clamp(detail, 0.0, 8.0);
    int whole = int(floor(d));
    for (int i = 0; i <= whole; i++) {
        sum += ndSpot(p * size, dimensions) * strength;
        total += strength;
        strength *= rough;
        size *= lacunarity;
    }
    float part = d - floor(d);
    float more = part > 0.0 ? sum + ndSpot(p * size, dimensions) * strength : sum;
    if (even < 0.5) return lerp(sum, more, part);
    return 0.5 * lerp(sum / total, more / (total + strength), part) + 0.5;
}

// Cells around random points: the cell whose point is nearest (xyz) and the distance to it (w).
float4 ndVoronoi(float3 p, float randomness, float flat2d) {
    float3 cell = floor(p);
    if (flat2d > 0.5) cell.z = 0.0;
    float3 f = p - cell;
    float best = 64.0;
    float3 found = cell;
    for (int z = -1; z <= 1; z++) {
        if (flat2d > 0.5 && z != 0) continue;
        for (int y = -1; y <= 1; y++) {
            for (int x = -1; x <= 1; x++) {
                float3 offset = float3(float(x), float(y), float(z));
                float3 at = offset + (flat2d > 0.5 ? ndCellFlat(cell + offset) : ndCell(cell + offset)) * randomness - f;
                if (flat2d > 0.5) at.z = 0.0;
                float d = length(at);
                if (d < best) {
                    best = d;
                    found = cell + offset;
                }
            }
        }
    }
    return float4(found, best);
}

float ndWaveShape(float n, float shape) {
    if (shape < 0.5) return 0.5 + 0.5 * sin(n - 1.5707963);
    float t = n / 6.2831853;
    if (shape < 1.5) return t - floor(t);
    return abs(t - floor(t + 0.5)) * 2.0;
}

float ndChecker(float3 p) {
    float3 q = floor((p + 0.000001) * 0.999999);
    return ndMod(q.x + q.y + q.z, 2.0) < 0.5 ? 0.0 : 1.0;
}

// A raised pattern: n turned as if the surface were displaced by height.
float3 ndBump(float3 n, float3 px, float3 py, float hx, float hy, float strength) {
    float3 rx = cross(py, n);
    float3 ry = cross(n, px);
    float det = dot(px, rx);
    float3 slope = (det < 0.0 ? -1.0 : 1.0) * (hx * rx + hy * ry);
    float3 made = celUnit(abs(det) * n - slope);
    return celUnit(lerp(n, made, saturate(strength)));
}
// End of node materials.
@end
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
                float strokes = celStrokes(vTexCoord0, length(fwidth(vTexCoord0)));
                vec4 materialMap = texture(uTexMaterial0, vTexCoordAdj0);
            @else
                vec3 bumpN = vec3(0.0, 0.0, 1.0);
                float strokes = 0.5;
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
            @if(o_nodes)
                // A mod's Blender nodes: directions in world space with Blender's axes, then the generated program.
                float3 nodeN = celUnit(vNodeN.xyz);
                float3 nodeT = celUnit(vNodeT - nodeN * dot(vNodeT, nodeN));
                float3 nodeB = cross(nodeN, nodeT) * vNodeN.w;
                float3 nodeP = vNodeP;
                float3 nodeI = celUnit(nodeT * vView.x + nodeB * vView.y + nodeN * vView.z);
                float3 nodeLA = nodeT * vLightA.x + nodeB * vLightA.y + nodeN * vLightA.z;
                float3 nodeLB = nodeT * vLightB.x + nodeB * vLightB.y + nodeN * vLightB.z;
                float3 nodeCA = vColA;
                float3 nodeCB = vColB;
                float3 nodeAmbient = vertexShade;
                if (vView.w <= 0.0) nodeAmbient = max(vertexShade - vColA * max(vLightA.z, 0.0) - vColB * max(vLightB.z, 0.0), float3(0.0, 0.0, 0.0));
                float3 nodeSun = dot(nodeLA, nodeLA) > 0.01 ? celUnit(nodeLA) : float3(0.0, 0.0, 1.0);
                float2 nodeUV = float2(vTexCoordAdj0.x, 1.0 - vTexCoordAdj0.y);
                float4 nodeTexture = float4(ndLinear(texVal0.rgb), texVal0.a);
                @if(o_node_soft)
                    // The texture without its pixel edges, for bump nodes, which would turn every edge into a ridge.
                    float2 softSize = float2(textureSize(uTex0, 0));
                    float2 softAt = vTexCoordAdj0 * softSize - 0.5;
                    float2 softPart = softAt - floor(softAt);
                    float2 softBack = 1.0 - softPart;
                    float2 softWeights[4];
                    softWeights[0] = softBack * softBack * softBack / 6.0;
                    softWeights[1] = (4.0 - 6.0 * softPart * softPart + 3.0 * softPart * softPart * softPart) / 6.0;
                    softWeights[2] = (4.0 - 6.0 * softBack * softBack + 3.0 * softBack * softBack * softBack) / 6.0;
                    softWeights[3] = softPart * softPart * softPart / 6.0;
                    float4 nodeTextureSoft = float4(0.0, 0.0, 0.0, 0.0);
                    for (int softY = 0; softY < 4; softY++) {
                        for (int softX = 0; softX < 4; softX++) {
                            float2 softSpot = (floor(softAt) + float2(float(softX), float(softY)) - 0.5) / softSize;
                            nodeTextureSoft += textureLod(uTex0, softSpot, 0.0) * (softWeights[softX].x * softWeights[softY].y);
                        }
                    }
                    nodeTextureSoft = float4(ndLinear(nodeTextureSoft.rgb), nodeTextureSoft.a);
                @end
                float nodeTime = uShading[1].z;
                float nodeFront = dot(nodeN, nodeI) >= 0.0 ? 1.0 : 0.0;
                float3 nodeBump = celUnit(nodeT * bumpN.x + nodeB * bumpN.y + nodeN * bumpN.z);
                // What the program sets: its surface (colour, normal, roughness, metal), how much of it there is, the light
                // it gives off by itself, and alpha, below 0 when it leaves the texture's own.
                float3 nodeColor = nodeTexture.rgb;
                float3 nodeNormal = nodeBump;
                float nodeRough = 1.0;
                float nodeMetal = 0.0;
                float nodeLit = 1.0;
                float3 nodeGlow = float3(0.0, 0.0, 0.0);
                float nodeAlpha = -1.0;
                #define nodeLight(n) ndLit(n, nodeLA, nodeLB, nodeCA, nodeCB, nodeAmbient)
                #define nodeShine(n, r) (materialShine(n, nodeI, celUnit(nodeLA), nodeCA, float3(1.0, 1.0, 1.0), r, 0.0) + materialShine(n, nodeI, celUnit(nodeLB), nodeCB, float3(1.0, 1.0, 1.0), r, 0.0))
                @{node_code}
                texVal0.rgb = ndGamma(nodeColor);
                if (nodeAlpha >= 0.0) {
                    if (nodeAlpha < 0.5) discard;
                    texVal0.a = nodeAlpha;
                }
                nodeNormal = celUnit(nodeNormal);
                bumpN = float3(dot(nodeNormal, nodeT), dot(nodeNormal, nodeB), dot(nodeNormal, nodeN));
                materialMap = float4(materialMap.r, saturate(nodeRough), saturate(nodeMetal), 1.0);
            @end
            Relit relit = celShade(vertexShade, bumpN, vView.xyz, vLightA, vLightB, vColA, vColB, strokes,
                                   uShading[0], uShading[1].x);
            vec3 ambientLight = vertexShade;
            if (vView.w <= 0.0) {
                ambientLight = max(vertexShade - vColA * max(vLightA.z, 0.0) - vColB * max(vLightB.z, 0.0), 0.0);
                // Not cel shaded: the vertex colour, plus the difference the normal map makes to both lights.
                relit.shade = clamp(vertexShade + vColA * (max(dot(bumpN, vLightA), 0.0) - max(vLightA.z, 0.0))
                                                + vColB * (max(dot(bumpN, vLightB), 0.0) - max(vLightB.z, 0.0)), 0.0, 1.0);
                relit.glow = vec3(0.0);
            }
            relit.shade = max(relit.shade - ambientLight * (1.0 - materialMap.r), 0.0);
            relit.glow *= 1.0 - materialMap.b;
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
            if (dot(vView.xyz, vView.xyz) > 0.0001 && materialMap != vec4(1.0, 1.0, 0.0, 1.0)) {
                texel.rgb = materialColor(texel.rgb, relit.shade, ambientLight, bumpN, vView.xyz, vLightA, vLightB, vColA,
                                          vColB, materialMap, uShading[1].y, vView.w > 0.0 ? 1.0 : 0.0);
            }
            texel.rgb = clamp(texel.rgb + relit.glow, 0.0, 1.0);
            @if(o_nodes) texel.rgb = saturate(texel.rgb * nodeLit + ndGamma(nodeGlow));
        @end

        @if(o_fog)
            @if(o_alpha)
                texel = vec4(mix(texel.rgb, vFog.rgb, vFog.a), texel.a);
            @else
                texel = mix(texel, vFog.rgb, vFog.a);
            @end
        @end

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

        @if(o_alpha)
            @if(o_alpha_threshold)
                if (texel.a < 8.0 / 256.0) discard;
            @end
            @if(o_invisible)
                texel.a = 0.0;
            @end
            @{vOutColor} = texel;
        @else
            @{vOutColor} = vec4(texel, 1.0);
        @end

        @if(srgb_mode)
            @{vOutColor} = fromLinear(@{vOutColor});
        @end

        @if(o_prim_depth)
            gl_FragDepth = prim_depth;
        @end
    }
@end