// Artist Hub screen effects for the OpenGL backend: bloom, ambient occlusion, distance
// haze and colour grading, run on the finished game frame before it is shown.
#include "ship/window/Window.h"
#if defined(ENABLE_OPENGL) && !defined(USE_OPENGLES)

#include <stdio.h>
#include <string>
#include "fast/backends/gfx_opengl.h"
#include "fast/backends/postfx_passes.h"
#include "fast/backends/postfx_shader.h"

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

// In front of the shared shader (postfx_shader.h). One program runs every pass.
const char* kPostFxFsHead = POSTFX_GLSL_VERSION R"GLSL(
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
};
PostFxGL sFx;

GLuint Compile(GLenum type, const std::string& text) {
    const char* source = text.c_str();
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
    GLuint fs = Compile(GL_FRAGMENT_SHADER, std::string(kPostFxFsHead) + kPostFxShaderSky + kPostFxShaderGrade +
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

    if (sFx.width != w || sFx.height != h) {
        for (int i = kPostFxFirstTarget; i < POSTFX_TEX_COUNT; i++) {
            int tw, th;
            PostFxTexSize(i, w, h, tw, th);
            MakeTexture(sFx.targets[i], tw, th);
        }
        sFx.width = w;
        sFx.height = h;
    }

    // Depth (for AO, haze and finding the sky): copied out of the game's depth buffer. Multisampled
    // depth can't be read this way, so those effects are skipped with MSAA.
    bool hasDepth = false;
    const bool wantDepth = effects && PostFxWantsDepth(s);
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
    const PostFxFrame frame = { w, h, effects, snapshot != 0, sky != 0, hasDepth };
    RunPostFxPasses(s, frame, [&](const PostFxPass& pass, const float(&params)[kPostFxParams][4]) {
        DrawPass(pass, textures, params);
    });
    if (s.menuBlur) {
        GetPostFxSettings().menuBackdrop = (uintptr_t)sFx.targets[POSTFX_MENU_SMOOTH];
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
    return effects ? (void*)(uintptr_t)sFx.targets[POSTFX_OUT] : GetFramebufferTextureId(fbId);
}

} // namespace Fast

#endif
