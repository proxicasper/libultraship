// Artist Hub screen effects for the OpenGL backend: bloom, ambient occlusion, distance
// haze and colour grading, run on the finished game frame before it is shown.
#include "ship/window/Window.h"
#if defined(ENABLE_OPENGL) && !defined(USE_OPENGLES)

#include <cmath>
#include <stdio.h>
#include <string>
#include <unordered_map>
#include <vector>
#include "fast/backends/gfx_opengl.h"
#include "fast/backends/gfx_opengl_effects.h"
#include "fast/backends/postfx_passes.h"
#include "fast/backends/postfx_shader.h"

namespace Fast {
namespace {

const char* kPostFxVs = POSTFX_GLSL_VERSION R"GLSL(
out vec2 vUv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    vUv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";

// In front of the shared shader (postfx_shader.h). One program runs every pass.
const char* kPostFxFsHead = POSTFX_GLSL_VERSION R"GLSL(
in vec2 vUv;
out vec4 oColor;
uniform vec4 P[40];
uniform sampler2D uTex0;
uniform sampler2D uTex1;
uniform sampler2D uTex2;
uniform sampler2D uTex3;
uniform sampler2D uTex4;
uniform sampler2D uTex5;
uniform sampler2D uTex6;
uniform sampler2D uTex7;
#define float2 vec2
#define float3 vec3
#define float4 vec4
#define lerp mix
#define frac fract
#define atan2(y, x) atan(y, x)
#define saturate(x) clamp(x, 0.0, 1.0)
#define TEX(t, uv) texture(t, uv)
#define DEPTH(uv) texture(uTex4, uv).r
#define PASS int(P[1].w + 0.5)
#define FX_LOOP
#define FX_BRANCH
)GLSL";

const char* kPostFxFsTail = R"GLSL(
void main() {
    oColor = postFxMain(vUv, gl_FragCoord.xy);
}
)GLSL";

struct PostFxGL {
    bool initialized = false;
    bool failed = false;
    GLuint program = 0, vao = 0, fbo = 0, depthFbo = 0;
    GLint locP = -1;
    GLuint targets[POSTFX_TEX_COUNT] = {}; // the textures the passes draw
    GLuint depth = 0;
    int width = 0, height = 0, depthWidth = 0, depthHeight = 0;
    // Shadows
    bool shadowsFailed = false;
    GLuint casterProgram = 0, casterVao = 0, casterVbo = 0, shadowFbo = 0, shadowMap = 0, shadowDepth = 0;
    GLuint picture = 0;
    int pictureWidth = 0, pictureHeight = 0;
    GLint locView = -1, locNear = -1, locCutOut = -1;
};
PostFxGL sFx;

bool BlurReady();
GLuint MenuBackdrop(GLuint shown, int width, int height);

// Draws what casts shadows into the shadow map, as seen from the light.
const char* kCasterVs = POSTFX_GLSL_VERSION R"GLSL(
in vec3 aPos;
in vec2 aUv;
out vec2 vUv;
out float vDepth;
uniform vec4 uView[4]; // ShadowMapView: across, depth
uniform float uNear;
void main() {
    vec4 p = vec4(aPos, 1.0);
    float w = dot(uView[2], p);
    vUv = aUv;
    // Whatever is nearer to the sun than the map reaches still casts its shadow.
    vDepth = max(dot(uView[3], p), 0.0);
    float z = uNear > 0.0 ? w - uNear : vDepth * w;
    gl_Position = vec4(vec2(dot(uView[0], p), dot(uView[1], p)) * 2.0 - w, z * 2.0 - w, w);
}
)GLSL";

const char* kCasterFs = POSTFX_GLSL_VERSION R"GLSL(
in vec2 vUv;
in float vDepth;
out vec4 oColor;
uniform sampler2D uTex;
uniform bool uCutOut;
void main() {
    if (uCutOut && texture(uTex, vUv).a < 0.5) {
        discard;
    }
    oColor = vec4(vDepth, 0.0, 0.0, 1.0);
}
)GLSL";

bool InitEffects() {
    GLuint vs = CompileGl(GL_VERTEX_SHADER, kPostFxVs);
    GLuint fs = CompileGl(GL_FRAGMENT_SHADER, std::string(kPostFxFsHead) + kPostFxShaderSky + kPostFxShaderGrade +
                                                kPostFxShaderMain + kPostFxFsTail);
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
    const char* names[kPostFxInputs] = { "uTex0", "uTex1", "uTex2", "uTex3", "uTex4", "uTex5", "uTex6", "uTex7" };
    for (int i = 0; i < kPostFxInputs; i++) {
        glUniform1i(glGetUniformLocation(sFx.program, names[i]), i);
    }
    glGenVertexArrays(1, &sFx.vao);
    glGenFramebuffers(1, &sFx.fbo);
    return true;
}

bool InitShadows() {
    const GLuint vs = CompileGl(GL_VERTEX_SHADER, kCasterVs);
    const GLuint fs = CompileGl(GL_FRAGMENT_SHADER, kCasterFs);
    if (vs == 0 || fs == 0) {
        return false;
    }
    sFx.casterProgram = glCreateProgram();
    glAttachShader(sFx.casterProgram, vs);
    glAttachShader(sFx.casterProgram, fs);
    glBindAttribLocation(sFx.casterProgram, 0, "aPos");
    glBindAttribLocation(sFx.casterProgram, 1, "aUv");
    glLinkProgram(sFx.casterProgram);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(sFx.casterProgram, GL_LINK_STATUS, &ok);
    if (!ok) {
        return false;
    }
    sFx.locView = glGetUniformLocation(sFx.casterProgram, "uView");
    sFx.locNear = glGetUniformLocation(sFx.casterProgram, "uNear");
    sFx.locCutOut = glGetUniformLocation(sFx.casterProgram, "uCutOut");
    glUseProgram(sFx.casterProgram);
    glUniform1i(glGetUniformLocation(sFx.casterProgram, "uTex"), 0);

    glGenVertexArrays(1, &sFx.casterVao);
    glGenBuffers(1, &sFx.casterVbo);
    glBindVertexArray(sFx.casterVao);
    glBindBuffer(GL_ARRAY_BUFFER, sFx.casterVbo);
    const GLsizei stride = sizeof(ShadowCasters::Vertex);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (const void*)offsetof(ShadowCasters::Vertex, pos));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, (const void*)offsetof(ShadowCasters::Vertex, uv));

    glGenTextures(1, &sFx.shadowMap);
    glBindTexture(GL_TEXTURE_2D, sFx.shadowMap);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R16, kShadowMaps * kShadowMapSize, kShadowMapSize, 0, GL_RED, GL_UNSIGNED_SHORT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenRenderbuffers(1, &sFx.shadowDepth);
    GLint renderbuffer = 0;
    glGetIntegerv(GL_RENDERBUFFER_BINDING, &renderbuffer);
    glBindRenderbuffer(GL_RENDERBUFFER, sFx.shadowDepth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, kShadowMaps * kShadowMapSize, kShadowMapSize);
    glBindRenderbuffer(GL_RENDERBUFFER, (GLuint)renderbuffer);
    glGenFramebuffers(1, &sFx.shadowFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, sFx.shadowFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sFx.shadowMap, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, sFx.shadowDepth);
    return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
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

// The textures the passes draw into, for a frame of w by h.
void MakeTargets(int w, int h) {
    if (sFx.width == w && sFx.height == h) {
        return;
    }
    for (int i = kPostFxFirstTarget; i < POSTFX_TEX_COUNT; i++) {
        int tw, th;
        PostFxTexSize(i, w, h, tw, th);
        MakeTexture(sFx.targets[i], tw, th);
    }
    sFx.width = w;
    sFx.height = h;
}

// Sets everything up on first use. False when the effects can't run here.
bool Ready() {
    if (!sFx.initialized) {
        sFx.initialized = true;
        sFx.failed = !InitEffects();
        if (sFx.failed) {
            fprintf(stderr, "[effects] screen effects disabled: setup failed\n");
        }
    }
    return !sFx.failed;
}

// Copies a framebuffer's depth, so it can be read while the game goes on drawing to it.
void CopyDepth(GLuint from, int w, int h) {
    if (sFx.depthWidth != w || sFx.depthHeight != h) {
        if (sFx.depth == 0) {
            glGenTextures(1, &sFx.depth);
        }
        glBindTexture(GL_TEXTURE_2D, sFx.depth);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, w, h, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, nullptr);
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
    glBindFramebuffer(GL_READ_FRAMEBUFFER, from);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, sFx.depthFbo);
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
}

// Copies a framebuffer's picture, so it can be read while it is drawn to.
void CopyPicture(GLuint from, int w, int h) {
    if (sFx.pictureWidth != w || sFx.pictureHeight != h) {
        MakeTexture(sFx.picture, w, h);
        sFx.pictureWidth = w;
        sFx.pictureHeight = h;
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, from);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, sFx.fbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sFx.picture, 0);
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
}

// One full-screen pass. `textures` holds every texture the passes can name, 0 for those there are none of.
void DrawPass(const PostFxPass& pass, const GLuint (&textures)[POSTFX_TEX_COUNT],
              const float (&params)[kPostFxParams][4]) {
    const GLuint target = textures[pass.target];
    glBindFramebuffer(GL_FRAMEBUFFER, sFx.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
    glViewport(0, 0, pass.width, pass.height);
    for (int i = 0; i < kPostFxInputs; i++) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, textures[pass.inputs[i]]);
    }
    glUniform4fv(sFx.locP, kPostFxParams, &params[0][0]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

} // namespace

bool GfxRenderingAPIOGL::ReadPicture(void* texture, uint32_t width, uint32_t height, std::vector<uint8_t>& rgba) {
    GLint bound = 0, alignment = 4, w = 0, h = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
    glGetIntegerv(GL_PACK_ALIGNMENT, &alignment);
    glBindTexture(GL_TEXTURE_2D, (GLuint)(uintptr_t)texture);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
    const bool fits = w == (GLint)width && h == (GLint)height;
    if (fits) {
        rgba.resize((size_t)width * height * 4);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        glPixelStorei(GL_PACK_ALIGNMENT, alignment);
    }
    glBindTexture(GL_TEXTURE_2D, (GLuint)bound);
    return fits;
}

bool GfxRenderingAPIOGL::FilmPicture(void* texture, uint32_t width, uint32_t height, int64_t number,
                                     const std::function<void(const uint8_t* rgba, int64_t number)>& arrived) {
    // Copied by the graphics card into buffers of its own, and read from those once the next ones are under way.
    struct Copy {
        GLuint buffer = 0;
        GLsync done = nullptr;
        int64_t number = 0;
    };
    static Copy sCopies[4];
    static size_t sOldest = 0, sCount = 0;
    static size_t sSize = 0;
    constexpr size_t kCopies = std::size(sCopies);

    GLint packing = 0;
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &packing);
    auto collect = [&](bool wait) {
        Copy& copy = sCopies[sOldest];
        const GLenum state = glClientWaitSync(copy.done, GL_SYNC_FLUSH_COMMANDS_BIT, wait ? 1000000000 : 0);
        if (state != GL_ALREADY_SIGNALED && state != GL_CONDITION_SATISFIED && !wait) {
            return false;
        }
        glDeleteSync(copy.done);
        copy.done = nullptr;
        glBindBuffer(GL_PIXEL_PACK_BUFFER, copy.buffer);
        if (const void* data = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr)sSize, GL_MAP_READ_BIT)) {
            arrived(static_cast<const uint8_t*>(data), copy.number);
            glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
        }
        sOldest = (sOldest + 1) % kCopies;
        sCount--;
        return true;
    };

    if (texture == nullptr) {
        while (sCount > 0) {
            collect(true);
        }
        for (Copy& copy : sCopies) {
            glDeleteBuffers(1, &copy.buffer);
            copy = {};
        }
        sSize = sOldest = 0;
        glBindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)packing);
        return true;
    }

    while (sCount > 0 && collect(sCount == kCopies)) {}
    if (number < 0) {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)packing);
        return true;
    }
    GLint bound = 0, alignment = 4, w = 0, h = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
    glGetIntegerv(GL_PACK_ALIGNMENT, &alignment);
    glBindTexture(GL_TEXTURE_2D, (GLuint)(uintptr_t)texture);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
    const size_t size = (size_t)width * height * 4;
    // Another size only after the last film's pictures were all handed over.
    const bool fits = w == (GLint)width && h == (GLint)height && (sSize == 0 || sSize == size);
    if (fits) {
        sSize = size;
        Copy& copy = sCopies[(sOldest + sCount) % kCopies];
        if (copy.buffer == 0) {
            glGenBuffers(1, &copy.buffer);
            glBindBuffer(GL_PIXEL_PACK_BUFFER, copy.buffer);
            glBufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)size, nullptr, GL_STREAM_READ);
        }
        glBindBuffer(GL_PIXEL_PACK_BUFFER, copy.buffer);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glPixelStorei(GL_PACK_ALIGNMENT, alignment);
        copy.done = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        copy.number = number;
        sCount++;
    }
    glBindTexture(GL_TEXTURE_2D, (GLuint)bound);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)packing);
    return fits;
}

void* GfxRenderingAPIOGL::PostProcess(int fbId, const PostFxSettings& s) {
    const FramebufferOGL& fb = mFrameBuffers[fbId];
    const int w = (int)fb.width, h = (int)fb.height;
    const bool effects = s.runEffects && s.Any();
    if (fb.clrbuf == 0 || w < 16 || h < 16 || sFx.failed || (!effects && !s.menuBlur)) {
        return GetFramebufferTextureId(fbId);
    }
    if (!Ready()) {
        return GetFramebufferTextureId(fbId);
    }

    auto snapshotOf = [&](int id) -> GLuint {
        if (id < 0 || (size_t)id >= mFrameBuffers.size()) {
            return 0;
        }
        const FramebufferOGL& snap = mFrameBuffers[id];
        return snap.width == fb.width && snap.height == fb.height ? snap.clrbuf : 0;
    };
    const GLuint snapshot = snapshotOf(s.hudSnapshotFb);
    const GLuint sky = PostFxWantsSky(s) ? snapshotOf(s.skySnapshotFb) : 0;

    const SavedGlState saved;

    MakeTargets(w, h);

    // Depth (for AO, haze and finding the sky): copied out of the game's depth buffer. Multisampled
    // depth can't be read this way, so those effects are skipped with MSAA.
    bool hasDepth = false;
    const bool wantDepth = effects && PostFxWantsDepth(s);
    if (wantDepth && s.freezeDepth) {
        hasDepth = sFx.depth != 0 && sFx.depthWidth == w && sFx.depthHeight == h;
    } else if (wantDepth && fb.has_depth_buffer && fb.msaa_level <= 1 && fb.fbo != 0) {
        CopyDepth(fb.fbo, w, h);
        hasDepth = true;
    }

    glUseProgram(sFx.program);
    glBindVertexArray(sFx.vao);
    GLuint textures[POSTFX_TEX_COUNT];
    for (int i = 0; i < POSTFX_TEX_COUNT; i++) {
        textures[i] = sFx.targets[i];
    }
    textures[POSTFX_SOURCE] = fb.clrbuf;
    textures[POSTFX_HUD_SNAPSHOT] = snapshot;
    textures[POSTFX_SKY_SNAPSHOT] = sky;
    textures[POSTFX_DEPTH] = hasDepth ? sFx.depth : 0;
    textures[POSTFX_SHADOW_MAP] = s.shadow.ready ? sFx.shadowMap : 0;
    const PostFxFrame frame = { w, h, effects, snapshot != 0, sky != 0, hasDepth, s.shadow.ready };
    RunPostFxPasses(s, frame, [&](const PostFxPass& pass, const float(&params)[kPostFxParams][4]) {
        DrawPass(pass, textures, params);
    });
    if (s.menuBlur) {
        GetPostFxSettings().menuBackdrop = (uintptr_t)sFx.targets[kMenuBackdrop];
    }
    return effects ? (void*)(uintptr_t)sFx.targets[POSTFX_OUT] : GetFramebufferTextureId(fbId);
}

void GfxRenderingAPIOGL::DrawSky(int fbId, int drawingFbId, const PostFxSettings& s) {
    const FramebufferOGL& fb = mFrameBuffers[fbId];
    if (fb.clrbuf == 0 || !Ready()) {
        return;
    }
    const SavedGlState saved;
    const PostFxPass pass = { POSTFX_PASS_SKY, POSTFX_OUT, (int)fb.width, (int)fb.height, {} };
    GLuint textures[POSTFX_TEX_COUNT] = {};
    textures[POSTFX_OUT] = fb.clrbuf;
    float params[kPostFxParams][4] = {};
    FillSkyParams(s, pass.width, pass.height, params);
    glUseProgram(sFx.program);
    glBindVertexArray(sFx.vao);
    DrawPass(pass, textures, params);
}

bool GfxRenderingAPIOGL::DrawShadows(int fbId, const ShadowCasters& casters, const PostFxSettings& s) {
    const FramebufferOGL& fb = mFrameBuffers[fbId];
    const int w = (int)fb.width, h = (int)fb.height;
    if (sFx.shadowsFailed || fb.fbo == 0 || !fb.has_depth_buffer || fb.msaa_level > 1 || w < 16 || h < 16 || !Ready()) {
        return false;
    }
    const SavedGlState saved;
    if (sFx.casterProgram == 0 && !InitShadows()) {
        fprintf(stderr, "[effects] shadows disabled: setup failed\n");
        sFx.shadowsFailed = true;
        return false;
    }

    // The shadow map, both sides of every triangle.
    glBindFramebuffer(GL_FRAMEBUFFER, sFx.shadowFbo);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    const GLfloat white[4] = { 1.0f, 1.0f, 1.0f, 1.0f }, deepest = 1.0f;
    glClearBufferfv(GL_COLOR, 0, white);
    glClearBufferfv(GL_DEPTH, 0, &deepest);
    glUseProgram(sFx.casterProgram);
    glBindVertexArray(sFx.casterVao);
    glBindBuffer(GL_ARRAY_BUFFER, sFx.casterVbo);
    const size_t vertexSize = sizeof(ShadowCasters::Vertex);
    const size_t solid = casters.solidVertices.size(), cutOut = casters.cutOutVertices.size();
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((solid + cutOut) * vertexSize), nullptr, GL_STREAM_DRAW);
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)(solid * vertexSize), casters.solidVertices.data());
    glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)(solid * vertexSize), (GLsizeiptr)(cutOut * vertexSize),
                    casters.cutOutVertices.data());
    glActiveTexture(GL_TEXTURE0);
    GLint scissor[4];
    glGetIntegerv(GL_SCISSOR_BOX, scissor);
    glEnable(GL_SCISSOR_TEST); // nothing drawn for one map may spill into the next
    for (int map = 0; map < (s.lamp.strength > 0.0f ? 3 : 2); map++) {
        const ShadowMapView view = GetShadowMapView(s.shadow, s.lamp, casters, map);
        glViewport(map * kShadowMapSize, 0, kShadowMapSize, kShadowMapSize);
        glScissor(map * kShadowMapSize, 0, kShadowMapSize, kShadowMapSize);
        glUniform4fv(sFx.locView, 4, &view.across[0][0]); // and the depth row behind it
        glUniform1f(sFx.locNear, view.zNear);
        glUniform1i(sFx.locCutOut, 0);
        glDrawArrays(GL_TRIANGLES, view.firstSolid, view.solidCount);
        glUniform1i(sFx.locCutOut, 1);
        for (size_t i = view.firstCutOut; i < casters.cutOuts.size(); i++) {
            const ShadowCasters::CutOut& batch = casters.cutOuts[i];
            glBindTexture(GL_TEXTURE_2D, batch.texture);
            glDrawArrays(GL_TRIANGLES, (GLint)solid + batch.first, batch.count);
        }
    }
    glScissor(scissor[0], scissor[1], scissor[2], scissor[3]);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);

    // Darken the picture so far.
    CopyDepth(fb.fbo, w, h);
    CopyPicture(fb.fbo, w, h);
    GLuint textures[POSTFX_TEX_COUNT] = {};
    textures[POSTFX_SOURCE] = sFx.picture;
    textures[POSTFX_SHADOW_MAP] = sFx.shadowMap;
    textures[POSTFX_DEPTH] = sFx.depth;
    textures[POSTFX_OUT] = fb.clrbuf;
    const PostFxPass pass = { POSTFX_PASS_SHADOW, POSTFX_OUT, w, h,
                              { POSTFX_SHADOW_MAP, POSTFX_SOURCE, POSTFX_NONE, POSTFX_NONE, POSTFX_DEPTH } };
    float params[kPostFxParams][4] = {};
    FillShadowParams(s, w, h, params);
    glUseProgram(sFx.program);
    glBindVertexArray(sFx.vao);
    glDisable(GL_BLEND);
    DrawPass(pass, textures, params);
    return true;
}

void GfxRenderingAPIOGL::BlurFramebuffer(int fbId, float strength) {
    if (fbId < 0 || fbId >= (int)mFrameBuffers.size()) {
        return;
    }
    const FramebufferOGL& fb = mFrameBuffers[fbId];
    const int w = (int)fb.width, h = (int)fb.height;
    if (fb.clrbuf == 0 || fb.msaa_level > 1 || w < 16 || h < 16 || !Ready()) {
        return;
    }
    const SavedGlState saved;
    MakeTargets(w, h);
    glUseProgram(sFx.program);
    glBindVertexArray(sFx.vao);
    GLuint textures[POSTFX_TEX_COUNT];
    std::copy(std::begin(sFx.targets), std::end(sFx.targets), textures);
    textures[POSTFX_SOURCE] = fb.clrbuf;
    RunBlurInPlace(BlurLookForStrength(strength), w, h,
                   [&](const PostFxPass& pass, const float(&params)[kPostFxParams][4]) {
                       DrawPass(pass, textures, params);
                   });
}

} // namespace Fast

#endif
