// Artist Hub screen effects for the OpenGL backend: bloom, ambient occlusion, distance
// haze and colour grading, run on the finished game frame before it is shown.
#include "ship/window/Window.h"
#if defined(ENABLE_OPENGL) && !defined(USE_OPENGLES)

#include <chrono>
#include <cmath>
#include <stdio.h>
#include <string>
#include <unordered_map>
#include <vector>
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
    const char* names[kPostFxInputs] = { "uTex0", "uTex1", "uTex2", "uTex3", "uTex4", "uTex5", "uTex6", "uTex7" };
    for (int i = 0; i < kPostFxInputs; i++) {
        glUniform1i(glGetUniformLocation(sFx.program, names[i]), i);
    }
    glGenVertexArrays(1, &sFx.vao);
    glGenFramebuffers(1, &sFx.fbo);
    return true;
}

bool InitShadows() {
    const GLuint vs = Compile(GL_VERTEX_SHADER, kCasterVs);
    const GLuint fs = Compile(GL_FRAGMENT_SHADER, kCasterFs);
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

// Keeps the state the game's renderer relies on, and puts it back at the end of the scope. In
// between, everything that would get in the way of a full-screen pass is off.
class SavedState {
  public:
    SavedState() {
        glGetIntegerv(GL_CURRENT_PROGRAM, &mProgram);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &mVao);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &mDrawFbo);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &mReadFbo);
        glGetIntegerv(GL_VIEWPORT, mViewport);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &mActive);
        for (int i = 0; i < kPostFxInputs; i++) {
            glActiveTexture(GL_TEXTURE0 + i);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &mTextures[i]);
        }
        glGetBooleanv(GL_COLOR_WRITEMASK, mMask);
        glGetBooleanv(GL_DEPTH_WRITEMASK, &mDepthMask);
        glGetIntegerv(GL_DEPTH_FUNC, &mDepthFunc);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &mArrayBuffer);
        glGetIntegerv(GL_BLEND_SRC_RGB, &mBlend[0]);
        glGetIntegerv(GL_BLEND_DST_RGB, &mBlend[1]);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &mBlend[2]);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &mBlend[3]);
        for (int i = 0; i < 5; i++) {
            mCaps[i] = glIsEnabled(kCaps[i]);
            glDisable(kCaps[i]);
        }
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    }
    ~SavedState() {
        for (int i = 0; i < kPostFxInputs; i++) {
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, (GLuint)mTextures[i]);
        }
        glActiveTexture((GLenum)mActive);
        glColorMask(mMask[0], mMask[1], mMask[2], mMask[3]);
        glDepthMask(mDepthMask);
        glDepthFunc((GLenum)mDepthFunc);
        glBindBuffer(GL_ARRAY_BUFFER, (GLuint)mArrayBuffer);
        glBlendFuncSeparate((GLenum)mBlend[0], (GLenum)mBlend[1], (GLenum)mBlend[2], (GLenum)mBlend[3]);
        for (int i = 0; i < 5; i++) {
            if (mCaps[i]) {
                glEnable(kCaps[i]);
            }
        }
        glViewport(mViewport[0], mViewport[1], mViewport[2], mViewport[3]);
        glBindVertexArray((GLuint)mVao);
        glUseProgram((GLuint)mProgram);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)mDrawFbo);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)mReadFbo);
    }
    SavedState(const SavedState&) = delete;
    SavedState& operator=(const SavedState&) = delete;

  private:
    static constexpr GLenum kCaps[5] = { GL_SCISSOR_TEST, GL_DEPTH_TEST, GL_BLEND, GL_CULL_FACE, GL_STENCIL_TEST };
    GLint mProgram = 0, mVao = 0, mDrawFbo = 0, mReadFbo = 0, mActive = 0;
    GLint mViewport[4] = {};
    GLint mTextures[kPostFxInputs] = {};
    GLboolean mMask[4] = {};
    GLboolean mDepthMask = GL_TRUE;
    GLint mDepthFunc = 0, mArrayBuffer = 0;
    GLint mBlend[4] = {};
    GLboolean mCaps[5] = {};
};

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

    const SavedState saved;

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
    PostFxFrame frame = { w, h, effects, snapshot != 0, sky != 0, hasDepth, s.shadow.ready };
    frame.menuBlurPasses = false; // the menu background is blurred below instead
    RunPostFxPasses(s, frame, [&](const PostFxPass& pass, const float(&params)[kPostFxParams][4]) {
        DrawPass(pass, textures, params);
    });
    if (s.menuBlur) {
        const GLuint shown = effects ? sFx.targets[POSTFX_OUT] : fb.clrbuf;
        const GLuint backdrop = BlurReady() ? MenuBackdrop(shown, w, h) : 0;
        GetPostFxSettings().menuBackdrop = (uintptr_t)backdrop;
    }
    return effects ? (void*)(uintptr_t)sFx.targets[POSTFX_OUT] : GetFramebufferTextureId(fbId);
}

void GfxRenderingAPIOGL::DrawSky(int fbId, int drawingFbId, const PostFxSettings& s) {
    const FramebufferOGL& fb = mFrameBuffers[fbId];
    if (fb.clrbuf == 0 || !Ready()) {
        return;
    }
    const SavedState saved;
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
    const SavedState saved;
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

namespace {

// What the plants and the ground under them share.
#define GRASS_WIND R"GLSL(
uniform float uTime;
// Smooth random hills, 0..1, that don't repeat.
float chance(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
float hills(vec2 p) {
    vec2 cell = floor(p), f = p - cell;
    f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    return mix(mix(chance(cell), chance(cell + vec2(1.0, 0.0)), f.x),
               mix(chance(cell + vec2(0.0, 1.0)), chance(cell + vec2(1.0, 1.0)), f.x), f.y);
}
// How hard it blows there. at: along the wind and across it, in gusts.
float gustAt(vec2 at, float travel) {
    float big = hills(vec2((at.x - travel) * 1.7, at.y * 0.9 + travel * 0.13));
    float small = hills(vec2((at.x - travel * 1.5) * 4.3 + 17.0, at.y * 2.6 - travel * 0.31 + 5.0));
    float calm = hills(vec2((at.x - travel * 0.8) * 0.45 + 41.0, at.y * 0.4 + uTime * 0.035));
    return smoothstep(0.25, 0.85, big * 0.68 + small * 0.32) * mix(0.35, 1.25, calm);
}
)GLSL"

// The ground under the plants, shared by the plants' roots and the ground itself so the two always match.
#define GRASS_UNDER R"GLSL(
const float kUnderCover = 0.8;  // how much of the ground takes on the grass's colour
const float kUnderShade = 0.08; // how much darker it is where the plants are thickest
)GLSL"

const char* kGrassVs = POSTFX_GLSL_VERSION GRASS_UNDER R"GLSL(
in vec3 aPos;
in vec4 aColor;
in vec2 aUv;
in float aHeight;
// Of the whole plant:
in vec3 aRoot;
in vec3 aShape; // turn, size, rank
in vec4 aTint;
in vec4 aGround;
in vec4 aNormal4; // the ground's normal; how much lighter or darker this plant was made
vec3 aNormal;
uniform mat4 uMatrix;
uniform vec4 uDepthRow;
uniform vec4 uEye;   // w: where the thinning starts
uniform vec4 uLight; // w: where the last plant ends
uniform vec2 uFog;
uniform vec4 uWind; // x, z: the way it blows; strength; gust size
uniform float uShine;
uniform float uFullUpTo; // GrassField::fullUpTo
uniform vec2 uLoose; // how much the parts of a plant move by themselves; how tall it's modelled
uniform sampler2D uSpots; // GrassWalker::spots
uniform vec4 uWalker;     // x, z: the middle of them; how wide they are together; seconds
uniform vec3 uSwap; // where the simpler shape for far away takes over (0: nowhere); 1 when drawing that one; how
                    // many plants are left there, 0..1
uniform vec3 uSwapBand; // GrassSwap: where this shape starts to grow or shrink, where it's done, how much they differ
uniform vec3 uPlant;    // the plant's colour on average
uniform vec3 uFarMatch; // the far shape's colours times this look as bright as the plant's
uniform vec3 uAmbient;
uniform vec3 uSunDirection[2];
uniform vec3 uSunColor[2];
uniform vec3 uCelLit;
uniform vec3 uCelDark;
uniform vec3 uCelSun;
uniform vec3 uCel; // edge, softness, 1 on cel shaded ground
uniform float uEven;
out float vTold;
out vec2 vUv;
out vec3 vGround;
out float vHeight;
out vec3 vColor;
out float vFog;
)GLSL" GRASS_WIND R"GLSL(void main() {
    aNormal = aNormal4.xyz;
    float dist = distance(aRoot, uEye.xyz);
    float keep = (uLight.w - dist) / (uLight.w - uEye.w);
    // GrassShare: with very thick grass, fewer of the plants further away. The far shape costs little: it keeps them.
    float share = uSwap.y > 0.5 ? 1.0 : uFullUpTo / max(dist, uFullUpTo);
    share *= share;
    keep *= share;
    float size = clamp((keep - aShape.z) * 8.0 / share, 0.0, 1.0) * aShape.y;
    if (uSwap.y > 0.5 && aShape.z > uSwap.z) {
        size = 0.0; // thinned out where the far shape takes over
    }
    if (uSwap.x > 0.0) {
        float swapped = smoothstep(uSwapBand.x, uSwapBand.y, dist / uSwap.x - uSwapBand.z * fract(aShape.z * 61.7));
        size *= uSwap.y > 0.5 ? swapped : 1.0 - swapped;
    }
    // Where fewer plants are left, they are wider, so the field looks as full.
    float wide = size * (1.0 + 0.8 * clamp(1.0 - keep, 0.0, 1.0));
    float s = sin(aShape.x), c = cos(aShape.x);
    vec3 p = aRoot + vec3((aPos.x * c + aPos.z * s) * wide, aPos.y * size * aTint.a * 3.984375,
                          (aPos.z * c - aPos.x * s) * wide);
    // Wind: gusts of every shape roll across the field the way it blows, small ones overtaking the big ones, with
    // calm spells in between. Nothing in it repeats.
    float strength = uWind.z;
    vec2 side = vec2(-uWind.y, uWind.x);
    vec2 at = vec2(dot(aRoot.xz, uWind.xy), dot(aRoot.xz, side)) / uWind.w;
    float travel = uTime * 0.19;
    // Every plant is its own: how stiff it is, and a moment late or early as a gust reaches it.
    float own = fract(sin(dot(aRoot.xz, vec2(12.9898, 78.233))) * 43758.5453);
    float stiff = 0.65 + 0.7 * fract(own * 23.17);
    // How loose the grass is, 0..1: stiff grass sways blade by blade; loose grass has no jitter of its own, it is
    // combed flat by the wind in long strokes and rises again slowly.
    // Past 1, the loosest: everything as at 1, only pushed further still, the foot giving way more.
    float more = max(uLoose.x - 1.0, 0.0);
    float L = min(uLoose.x, 1.0);
    // How much each point of the plant moves, from its foot up. Loose grass bends from right at the root.
    float sway = mix(aColor.a, sqrt(aColor.a), L);
    // Painted wind: before anything is looked up, the field is bent by a slow swirl, so gusts and their fronts run in
    // curved, branching strokes instead of straight bands, and the blades are combed along those curves.
    vec2 swirl = vec2(hills(at * 0.55 + vec2(3.0, travel * 0.6)), hills(at * 0.55 + vec2(19.0, 7.0 - travel * 0.5))) - 0.5;
    vec2 bent = at + swirl * 1.4;
    float late = (fract(own * 7.31) - 0.5) * 0.09 * (1.0 - 0.7 * L);
    // Loose grass goes down at once and comes up slowly: it still feels a gust that has just gone by.
    float gust = max(gustAt(bent, travel - late), gustAt(bent, travel - late - 0.11) * 0.85 * L);
    // Narrow, wavering fronts inside the gusts, a few steps apart: these bend the blades furthest.
    float waver = (hills(bent * 2.7 + vec2(9.0, uTime * 0.04)) - 0.5) * 0.3;
    vec2 frontAt = vec2((bent.x - travel * 1.3 + waver) * 7.0 + 23.0, bent.y * 1.9 + travel * 0.2);
    float front = smoothstep(0.42, 0.92, hills(frontAt));
    front = max(front, smoothstep(0.42, 0.92, hills(frontAt + vec2(1.0, 0.0))) * 0.85 * L); // the one just gone by
    front *= 0.3 + 0.7 * min(gust, 1.0);
    // Every plant flutters at its own pace, more when a gust passes; bigger plants sway slower. The flutter swells and
    // dies down on its own, never in an even beat. Loose grass hardly has any.
    float jitter = mix(1.0, 0.12, L);
    float pace = (0.75 + 0.5 * fract(own * 57.31)) * inversesqrt(clamp(aShape.y, 0.4, 3.0));
    float swell = hills(vec2(uTime * 0.35 * pace + own * 40.0, own * 13.0)) * 1.6;
    float flutter = (sin(uTime * 3.1 * pace + own * 6.2832) * 0.22 + sin(uTime * 4.37 * pace + own * 10.7) * 0.1 +
                     sin(uTime * 7.9 * pace + own * 3.3) * 0.05) * swell * (0.4 + gust) * jitter;
    // The wind veers from place to place and over time, and follows the swirl's strokes.
    float veer = (hills(vec2(at.x - travel, at.y) * 0.8 + vec2(71.0, uTime * 0.05)) - 0.5) * 1.1 + swirl.y * 1.6;
    // Loose grass: swirls a few steps across drift along with the wind and comb neighbouring clumps different ways,
    // most while a gust is on them, and every plant leans a little its own way.
    vec2 eddy = aRoot.xz / 420.0 - uWind.xy * uTime * (0.2 * uWind.w / 420.0);
    veer += ((hills(eddy + vec2(5.0, 11.0)) - 0.5) * 2.6 * (0.4 + gust) + (fract(own * 3.7) - 0.5) * 0.5) * L;
    vec2 blow = uWind.xy * cos(veer) + side * sin(veer);
    float tall = max(p.y - aRoot.y, 0.0);
    float bend = strength * sway * (0.2 + 0.65 * gust + 0.45 * front * (1.0 + 0.6 * L) + flutter) * stiff;
    vec2 lean = (blow * bend + side * strength * sway * flutter * 0.12) * tall * 0.45;
    // Loose: the tips bend further downwind than the rest, so the blade curves instead of leaning as one stiff sheet;
    // the loosest lies down under a front. Each blade bends in one smooth curve the way the wind blows, never in waves.
    vec3 part = aPos / max(uLoose.y, 0.01);
    float loose = L * (1.0 + 1.8 * L + 3.0 * more) * strength * (0.6 + 1.4 * gust + 0.6 * front * L) * stiff;
    float trail = aHeight * 0.5;
    float whip = (sin(uTime * 2.3 * pace + own * 6.2832 - trail) * 0.6 +
                  sin(uTime * 4.1 * pace + own * 17.0 - trail * 1.7) * 0.4) * mix(1.0, 0.75, L); // flaps downwind
    vec2 own2 = vec2(sin(uTime * 4.9 * pace + own * 31.0 + dot(part, vec3(1.5, -1.0, 1.1))),
                     sin(uTime * 6.7 * pace + own * 13.0 + dot(part, vec3(-1.3, -1.2, 1.8)))) * jitter;
    lean += (blow * (0.55 + whip * 0.55) * 0.6 + side * whip * 0.04 + own2 * 0.06) * loose * aHeight * sqrt(sway) *
            tall * 0.9;
    // Bends rather than stretches: every point swings round on a circle about the root, as far as the wind says along
    // that circle, so the blade keeps its length however hard it blows and never dips into the ground.
    // The simpler shape for far away is often one flat card: swaying hard would show it, so it only sways a little.
    if (uSwap.y > 0.5) {
        lean *= 0.3;
    }
    float pushed = length(lean);
    if (pushed > 0.0001 && tall > 0.0001) {
        // Eases towards lying down rather than stopping there, so blades never all end up with the same curve. A loose
        // blade's foot only tips so far while its upper part goes on bending, so it curls over like a ribbon instead of
        // leaning as one stiff piece.
        float cap = mix(1.3, mix(0.35 + 0.3 * more, 1.5, clamp(aColor.a, 0.0, 1.0)), L);
        float angle = cap * (1.0 - exp(-(pushed / tall) / cap));
        p.xz += lean / pushed * tall * sin(angle);
        p.y -= tall * (1.0 - cos(angle));
    }
    // Brushed by whoever walks through: StepWalker in Grass.cpp says how the grass swings there. Short grass hardly
    // notices.
    float whole = tall / max(aHeight, 0.02);
    float around = 1.0 - smoothstep(0.75, 0.97, distance(aRoot.xz, uWalker.xy) * 2.0 / uWalker.z);
    if (uWalker.z > 0.0 && whole > 10.0 && around > 0.0) {
        float other = fract(own * 91.7);
        vec4 spot = textureLod(uSpots, (aRoot.xz + (vec2(own, other) - 0.5) * 9.0) / uWalker.z, 0.0);
        float turn = (fract(own * 37.9) - 0.5) * 1.1;
        vec2 over = mat2(cos(turn), sin(turn), -sin(turn), cos(turn)) * spot.xy * (0.7 + 0.6 * other);
        float tremble = uWalker.w * (11.0 + 7.0 * other) + own * 6.2832;
        over += vec2(sin(tremble), cos(tremble * 0.83 + 1.0)) * spot.z * 0.1;
        over *= around * smoothstep(12.0, 26.0, whole) * (1.0 - smoothstep(30.0, 60.0, abs(spot.w - aRoot.y)));
        float far = length(over);
        over *= 0.85 / max(far, 0.85) * aHeight; // curved: the tips furthest, the roots not at all
        p.xz += over * tall;
        p.y -= tall * (1.0 - sqrt(1.0 - min(dot(over, over), 0.9)));
    }
    vec4 pos = vec4(p, 1.0);
    gl_Position = uMatrix * pos;
    // Where a front bends the blades over, they catch the light, most at the tips. The rest gets a little darker,
    // so the field as a whole stays as bright as it was.
    float shine = uSwap.y > 0.5 ? 0.0 : uShine * (front - 0.12) * aColor.a * min(strength * 2.0, 1.0);
    vUv = aUv;
    // The ground as the game shows it here, to fade the roots into.
    vec3 light = uAmbient;
    for (int i = 0; i < 2; i++) {
        light += uSunColor[i] * max(dot(aNormal, uSunDirection[i]), 0.0);
    }
    light = min(light, vec3(1.0));
    vec3 lit = uLight.rgb;
    if (uCel.z > 0.5) {
        vec3 up = dot(aNormal, aNormal) > 0.01 ? normalize(aNormal) : vec3(0.0, 1.0, 0.0);
        light = lit = mix(uCelDark, uCelLit, smoothstep(uCel.x - uCel.y, uCel.x + uCel.y, dot(up, uCelSun)));
    }
    vec3 tint = aTint.rgb * 3.984375;
    float level = 1.0 + aNormal4.w;
    vec3 painted = tint / max(level, 0.05); // without what makes this plant lighter or darker than the rest
    if (uSwap.y > 0.5) {
        // Far away each plant is one patch of colour, so it only keeps a third of how much lighter or darker it is.
        tint *= uFarMatch * (1.0 + (level - 1.0) * 0.35) / max(level, 0.05);
    }
    vColor = aColor.rgb * tint * (1.0 + 1.1 * shine) * lit;
    vGround = aGround.rgb * (aGround.a > 0.5 ? light : vec3(1.0));
    vGround = mix(vGround, min(uPlant * painted * lit, vec3(1.0)), kUnderCover);
    float bright = dot(lit, vec3(0.299, 0.587, 0.114));
    vTold = uEven > 0.0 ? clamp(sqrt(bright / uEven * 0.5), 0.01, 1.0) * 254.0 / 255.0 : 1.0;
    vHeight = aHeight;
    vFog = clamp(dot(uDepthRow, pos) / max(gl_Position.w, 0.001) * uFog.x + uFog.y, 0.0, 1.0);
}
)GLSL";

// Contrast and saturation for the plants and the ground under them, shared so the two always match. 1: unchanged.
#define GRASS_ADJUST R"GLSL(
const float kContrastMiddle = 0.5; // the brightness that stays the same as contrast changes
uniform float uContrast;
uniform float uSaturation;
float valueOf(vec3 color) {
    return dot(color, vec3(0.299, 0.587, 0.114));
}
// Only moves light and dark apart: all three channels are scaled by the same amount, so the hue and the saturation stay.
vec3 withContrast(vec3 color) {
    float value = max(valueOf(color), 0.001);
    float wanted = max(kContrastMiddle + (value - kContrastMiddle) * uContrast, 0.0);
    float brightest = max(max(color.r, color.g), max(color.b, 0.001));
    return color * min(wanted / value, max(1.0 / brightest, 1.0)); // no channel runs past full
}
vec3 withSaturation(vec3 color) {
    return clamp(mix(vec3(valueOf(color)), color, uSaturation), 0.0, 1.0);
}
vec3 adjusted(vec3 color) {
    return withSaturation(withContrast(color));
}
)GLSL"

const char* kGrassFs = POSTFX_GLSL_VERSION GRASS_ADJUST R"GLSL(
in vec2 vUv;
in vec3 vColor;
in vec3 vGround;
in float vHeight;
in float vFog;
in float vTold;
uniform vec3 uFogColor;
uniform float uRootBlend;
uniform sampler2D uPicture;
uniform vec2 uPictureSize; // in pixels; 0: no picture
out vec4 oColor;
void main() {
    vec3 color = vColor;
    if (uPictureSize.x > 0.0) {
        vec4 picture = texture(uPicture, vUv);
        // Far away, small blades average out to nearly nothing; this keeps them from vanishing.
        vec2 dx = dFdx(vUv) * uPictureSize, dy = dFdy(vUv) * uPictureSize;
        float level = max(0.5 * log2(max(max(dot(dx, dx), dot(dy, dy)), 1e-8)), 0.0);
        if (picture.a * (1.0 + 0.25 * level) < 0.5) {
            discard;
        }
        color *= picture.rgb;
    }
    color = min(color, vec3(1.0));
    if (uRootBlend > 0.0) {
        color = mix(vGround, color, smoothstep(0.0, uRootBlend, vHeight));
    }
    oColor = vec4(mix(adjusted(color), uFogColor, vFog), vTold);
}
)GLSL";

const char* kGrassGroundVs = POSTFX_GLSL_VERSION R"GLSL(
in vec3 aPos;
in vec4 aTint;
in vec4 aFacing; // the ground's normal; how thickly plants grow
uniform mat4 uMatrix;
uniform vec4 uDepthRow;
uniform vec4 uEye;
uniform vec2 uFog;
uniform vec4 uWind;
out vec3 vPos;
out vec3 vTint;
out vec3 vNormal;
out float vWhere;
out float vGust;
out float vFog;
)GLSL" GRASS_WIND R"GLSL(
void main() {
    vPos = aPos;
    vTint = aTint.rgb * 3.984375;
    vNormal = aFacing.xyz;
    vWhere = aFacing.w;
    vec2 at = vec2(dot(aPos.xz, uWind.xy), dot(aPos.xz, vec2(-uWind.y, uWind.x))) / uWind.w;
    vGust = gustAt(at, uTime * 0.19);
    // A little nearer, so it lies on the ground it was painted on.
    vec4 pos = vec4(mix(aPos, uEye.xyz, 0.002), 1.0);
    gl_Position = uMatrix * pos;
    vFog = clamp(dot(uDepthRow, pos) / max(gl_Position.w, 0.001) * uFog.x + uFog.y, 0.0, 1.0);
}
)GLSL";

const char* kGrassGroundFs = POSTFX_GLSL_VERSION GRASS_UNDER GRASS_ADJUST R"GLSL(
in vec3 vPos;
in vec3 vTint;
in vec3 vNormal;
in float vWhere;
in float vGust;
in float vFog;
uniform vec4 uEye;
uniform vec4 uLight;
uniform vec4 uWind;
uniform vec3 uFogColor;
uniform vec3 uCelLit;
uniform vec3 uCelDark;
uniform vec3 uCelSun;
uniform vec3 uCel;
uniform vec3 uPlant; // its colour
out vec4 oColor;
uniform vec3 uCover; // how much of the ground full paint covers, from the side and from above; how much it varies
)GLSL" GRASS_WIND R"GLSL(
void main() {
    vec3 away = vPos - uEye.xyz;
    float dist = max(length(away), 1.0);
    float down = abs(away.y) / dist;
    // The plants that are left out here (kGrassVs: fewer but wider), and how much of the ground they would hide.
    float keep = clamp((uLight.w - dist) / (uLight.w - uEye.w), 0.0, 1.0);
    float missing = 1.0 - min(keep * (1.0 + 0.8 * (1.0 - keep)), 1.0);
    float thick = (uCover.x * sqrt(1.0 - down * down) + uCover.y * down) / max(down, 0.2);
    // As many plants as the paint grows, at the size it grows them (Grass.cpp: thinner paint, smaller plants), and
    // thin paint stays thin however much grass full paint would be: patches look like patches, not like a whole field.
    float grown = vWhere * (0.6 + 0.4 * vWhere) * (0.6 + 0.4 * vWhere);
    // Never all of it: the ground's own picture keeps it from looking flat.
    float cover = 0.85 * (1.0 - exp(-thick * grown * missing)) * smoothstep(0.0, 0.6, vWhere);
    // Between the plants the ground is as green as they are, or it shows as dark holes.
    cover = max(cover, kUnderCover * smoothstep(0.0, 0.6, vWhere));
    vec3 light = uLight.rgb;
    if (uCel.z > 0.5) {
        vec3 up = dot(vNormal, vNormal) > 0.01 ? normalize(vNormal) : vec3(0.0, 1.0, 0.0);
        light = mix(uCelDark, uCelLit, smoothstep(uCel.x - uCel.y, uCel.x + uCel.y, dot(up, uCelSun)));
    }
    // Clumps, and the wind still passing over where no plant bends.
    float clumps = hills(vPos.xz / 45.0) * 0.6 + hills(vPos.xz / 170.0) * 0.4 - 0.5;
    // Tufts and blades, as far as they are big enough to see.
    float pixel = max(length(fwidth(vPos.xz)), 0.001);
    float grain = (hills(vPos.xz / 16.0) - 0.5) * clamp(1.5 - pixel / 16.0, 0.0, 1.0) +
                  (hills(vPos.xz / 5.0 + 7.0) - 0.5) * clamp(1.5 - pixel / 5.0, 0.0, 1.0);
    // Calm where plants stand on it; where they are left out, it has to look like them.
    float busy = mix(0.25, 1.0, missing);
    float look = 1.0 + (0.06 + clumps * (0.25 + uCover.z) + grain * 0.75) * busy + (vGust - 0.45) * 0.3 * min(uWind.z, 1.0);
    vec3 color = mix(adjusted(min(uPlant * vTint * light * look, vec3(1.0))), uFogColor, vFog);
    // Light that got caught in the plants doesn't reach the ground.
    float shade = kUnderShade * (1.0 - exp(-(uCover.x + uCover.y) * grown)) * (1.0 - vFog) * (1.0 - missing);
    oColor = vec4(color * cover, 1.0 - (1.0 - cover) * (1.0 - shade));
}
)GLSL";

struct GrassGl {
    bool tried = false;
    GLuint program = 0, vao = 0, vbo = 0, corners = 0, spots = 0;
    uint32_t generation = 0;
    struct Cell {
        uint32_t stamp;
        GLuint vbo;
    };
    std::unordered_map<uint32_t, Cell> cells; // the plants of each cell that has been in view
    GLint matrix, depthRow, eye, light, fog, fogColor, wind, time, walker, swap, swapBand, farMatch, plantColor, fullUpTo, shine, contrast, saturation, loose, pictureSize, rootBlend, ambient, sunDirection, sunColor, celLit, celDark, celSun, cel, even;
    std::vector<GLuint> pictures;
} sGrass;

struct GrassGroundGl {
    bool tried = false;
    GLuint program = 0, vao = 0, vbo = 0;
    uint32_t generation = 0;
    struct Part {
        GLint first;
        GLsizei count;
    };
    std::vector<Part> parts; // each plant's ground
} sGrassGround;

bool InitGrassGround() {
    sGrassGround.tried = true;
    const GLuint vs = Compile(GL_VERTEX_SHADER, kGrassGroundVs), fs = Compile(GL_FRAGMENT_SHADER, kGrassGroundFs);
    if (vs == 0 || fs == 0) {
        return false;
    }
    const GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glBindAttribLocation(program, 0, "aPos");
    glBindAttribLocation(program, 1, "aTint");
    glBindAttribLocation(program, 2, "aFacing");
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        return false;
    }
    glGenVertexArrays(1, &sGrassGround.vao);
    glGenBuffers(1, &sGrassGround.vbo);
    glBindVertexArray(sGrassGround.vao);
    glBindBuffer(GL_ARRAY_BUFFER, sGrassGround.vbo);
    const GLsizei stride = sizeof(GrassGroundCorner);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (const void*)offsetof(GrassGroundCorner, pos));
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, (const void*)offsetof(GrassGroundCorner, tint));
    glVertexAttribPointer(2, 4, GL_BYTE, GL_TRUE, stride, (const void*)offsetof(GrassGroundCorner, normal));
    for (int i = 0; i < 3; i++) {
        glEnableVertexAttribArray(i);
    }
    sGrassGround.program = program;
    return true;
}

void UploadGrassGround(const GrassField& field) {
    std::vector<GrassGroundCorner> corners;
    corners.reserve(field.ground.size() * 3);
    sGrassGround.parts.assign(field.plants.size(), { 0, 0 });
    for (const GrassCell& cell : field.cells) { // in the order of their plants
        GrassGroundGl::Part& part = sGrassGround.parts[cell.plant];
        if (part.count == 0) {
            part.first = (GLint)corners.size();
        }
        part.count += (GLsizei)cell.count * 3;
        for (uint32_t i = cell.first; i < cell.first + cell.count; i++) {
            for (GrassGroundCorner corner : field.ground[i].corners) {
                corner.where /= 2; // sent along with the normal, as a signed byte
                corners.push_back(corner);
            }
        }
    }
    glBindBuffer(GL_ARRAY_BUFFER, sGrassGround.vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(corners.size() * sizeof(GrassGroundCorner)), corners.data(),
                 GL_STATIC_DRAW);
    sGrassGround.generation = field.generation;
}

bool InitGrass() {
    sGrass.tried = true;
    if (glVertexAttribDivisor == nullptr || glDrawElementsInstanced == nullptr) {
        return false; // needs OpenGL 3.3
    }
    const GLuint vs = Compile(GL_VERTEX_SHADER, kGrassVs), fs = Compile(GL_FRAGMENT_SHADER, kGrassFs);
    if (vs == 0 || fs == 0) {
        return false;
    }
    const GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    const char* names[9] = { "aPos",   "aColor", "aUv",     "aHeight", "aRoot",
                             "aShape", "aTint",  "aGround", "aNormal4" };
    for (int i = 0; i < 9; i++) {
        glBindAttribLocation(program, i, names[i]);
    }
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        return false;
    }
    sGrass.matrix = glGetUniformLocation(program, "uMatrix");
    sGrass.depthRow = glGetUniformLocation(program, "uDepthRow");
    sGrass.eye = glGetUniformLocation(program, "uEye");
    sGrass.light = glGetUniformLocation(program, "uLight");
    sGrass.fog = glGetUniformLocation(program, "uFog");
    sGrass.fogColor = glGetUniformLocation(program, "uFogColor");
    sGrass.wind = glGetUniformLocation(program, "uWind");
    sGrass.time = glGetUniformLocation(program, "uTime");
    sGrass.walker = glGetUniformLocation(program, "uWalker");
    sGrass.swap = glGetUniformLocation(program, "uSwap");
    sGrass.swapBand = glGetUniformLocation(program, "uSwapBand");
    sGrass.farMatch = glGetUniformLocation(program, "uFarMatch");
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "uSpots"), 1);
    glGenTextures(1, &sGrass.spots);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, sGrass.spots);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, GrassWalker::kCells, GrassWalker::kCells, 0, GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glActiveTexture(GL_TEXTURE0);
    sGrass.shine = glGetUniformLocation(program, "uShine");
    sGrass.plantColor = glGetUniformLocation(program, "uPlant");
    sGrass.fullUpTo = glGetUniformLocation(program, "uFullUpTo");
    sGrass.loose = glGetUniformLocation(program, "uLoose");
    sGrass.rootBlend = glGetUniformLocation(program, "uRootBlend");
    sGrass.contrast = glGetUniformLocation(program, "uContrast");
    sGrass.saturation = glGetUniformLocation(program, "uSaturation");
    sGrass.ambient = glGetUniformLocation(program, "uAmbient");
    sGrass.sunDirection = glGetUniformLocation(program, "uSunDirection");
    sGrass.sunColor = glGetUniformLocation(program, "uSunColor");
    sGrass.celLit = glGetUniformLocation(program, "uCelLit");
    sGrass.celDark = glGetUniformLocation(program, "uCelDark");
    sGrass.celSun = glGetUniformLocation(program, "uCelSun");
    sGrass.cel = glGetUniformLocation(program, "uCel");
    sGrass.even = glGetUniformLocation(program, "uEven");
    sGrass.pictureSize = glGetUniformLocation(program, "uPictureSize"); // uPicture stays at unit 0
    glGenVertexArrays(1, &sGrass.vao);
    glGenBuffers(1, &sGrass.vbo);
    glGenBuffers(1, &sGrass.corners);
    glBindVertexArray(sGrass.vao);
    glBindBuffer(GL_ARRAY_BUFFER, sGrass.vbo);
    const GLsizei stride = sizeof(GrassVertex);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (const void*)offsetof(GrassVertex, pos));
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, (const void*)offsetof(GrassVertex, color));
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, (const void*)offsetof(GrassVertex, uv));
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, stride, (const void*)offsetof(GrassVertex, height));
    for (int i = 0; i < 9; i++) {
        glEnableVertexAttribArray(i);
        glVertexAttribDivisor(i, i < 4 ? 0 : 1);
    }
    sGrass.program = program;
    return true;
}

// Points the plant attributes at a cell's plants, uploading them when they are new.
void BindGrassCell(uint32_t index, const GrassCell& cell) {
    GrassGl::Cell& own = sGrass.cells.try_emplace(index, GrassGl::Cell{ 0, 0 }).first->second;
    if (own.vbo == 0) {
        glGenBuffers(1, &own.vbo);
    }
    glBindBuffer(GL_ARRAY_BUFFER, own.vbo);
    if (own.stamp != cell.stamp) {
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(cell.copies.size() * sizeof(GrassCopy)), cell.copies.data(),
                     GL_STATIC_DRAW);
        own.stamp = cell.stamp;
    }
    const GLsizei stride = sizeof(GrassCopy);
    glVertexAttribPointer(4, 3, GL_FLOAT, GL_FALSE, stride, (const void*)offsetof(GrassCopy, root));
    glVertexAttribPointer(5, 3, GL_FLOAT, GL_FALSE, stride, (const void*)offsetof(GrassCopy, turn));
    glVertexAttribPointer(6, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, (const void*)offsetof(GrassCopy, tint));
    glVertexAttribPointer(7, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, (const void*)offsetof(GrassCopy, ground));
    glVertexAttribPointer(8, 4, GL_BYTE, GL_TRUE, stride, (const void*)offsetof(GrassCopy, normal));
}

// Frees what belongs to another field, or to cells forgotten since.
void ForgetGrassCells(const GrassField& field, bool all) {
    for (auto it = sGrass.cells.begin(); it != sGrass.cells.end();) {
        if (all || it->first >= field.cells.size() || field.cells[it->first].stamp == 0) {
            glDeleteBuffers(1, &it->second.vbo);
            it = sGrass.cells.erase(it);
        } else {
            ++it;
        }
    }
}

void UploadGrassPictures(const GrassField& field) {
    glDeleteTextures((GLsizei)sGrass.pictures.size(), sGrass.pictures.data());
    sGrass.pictures.assign(field.pictures.size(), 0);
    glGenTextures((GLsizei)sGrass.pictures.size(), sGrass.pictures.data());
    for (size_t i = 0; i < field.pictures.size(); i++) {
        const GrassPicture& picture = field.pictures[i];
        glBindTexture(GL_TEXTURE_2D, sGrass.pictures[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)picture.width, (GLsizei)picture.height, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, picture.rgba.data());
        glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    }
}

} // namespace

void GfxRenderingAPIOGL::DrawGrass(const GrassField& field, const GrassFrame& frame) {
    if (sGrass.tried && sGrass.program == 0) {
        return;
    }
    const SavedState saved;
    if (!sGrass.tried && !InitGrass()) {
        fprintf(stderr, "[effects] painted grass disabled: setup failed\n");
        return;
    }
    glBindVertexArray(sGrass.vao);
    glActiveTexture(GL_TEXTURE0);
    ForgetGrassCells(field, sGrass.generation != field.generation);
    if (sGrass.generation != field.generation) {
        UploadGrassPictures(field);
        glBindBuffer(GL_ARRAY_BUFFER, sGrass.vbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(field.vertices.size() * sizeof(GrassVertex)), field.vertices.data(),
                     GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sGrass.corners); // the vertex array keeps it
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(field.corners.size() * sizeof(uint32_t)),
                     field.corners.data(), GL_STATIC_DRAW);
        sGrass.generation = field.generation;
    }
    glEnable(GL_SCISSOR_TEST);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LEQUAL);
    glUseProgram(sGrass.program);
    glUniformMatrix4fv(sGrass.matrix, 1, GL_FALSE, &frame.matrix[0][0]);
    glUniform4fv(sGrass.depthRow, 1, frame.depthRow);
    glUniform2f(sGrass.fog, frame.fogMul, frame.fogOffset);
    glUniform3fv(sGrass.fogColor, 1, frame.fogColor);
    glUniform4fv(sGrass.wind, 1, frame.wind);
    glUniform1f(sGrass.time, frame.time);
    glUniform1f(sGrass.shine, field.windShine);
    glUniform1f(sGrass.contrast, field.contrast);
    glUniform1f(sGrass.saturation, field.saturation);
    glUniform1f(sGrass.fullUpTo, frame.fullUpTo);
    const GrassWalker& walker = field.walker;
    const bool walked = !walker.spots.empty();
    glUniform4f(sGrass.walker, walker.at[0], walker.at[2], walked ? GrassWalker::kCells * GrassWalker::kCell : 0.0f,
                walker.clock);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, sGrass.spots);
    if (walked) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GrassWalker::kCells, GrassWalker::kCells, GL_RGBA, GL_FLOAT,
                        walker.spots.data());
    }
    glActiveTexture(GL_TEXTURE0);
    glUniform3fv(sGrass.ambient, 1, field.ambient);
    glUniform3fv(sGrass.sunDirection, 2, &field.sunDirection[0][0]);
    glUniform3fv(sGrass.sunColor, 2, &field.sunColor[0][0]);
    glUniform3fv(sGrass.celLit, 1, field.celLit);
    glUniform3fv(sGrass.celDark, 1, field.celDark);
    glUniform3fv(sGrass.celSun, 1, field.celSun);
    glUniform3f(sGrass.cel, field.celEdge, field.celSoft, field.cel ? 1.0f : 0.0f);
    glUniform1f(sGrass.even, field.evenLight);
    const GrassPlant* shown = nullptr;
    const GrassShape* used = nullptr;
    const auto draw = [&](const GrassShape& shape, float swap, bool away, uint32_t copies) {
        if (&shape != used) {
            used = &shape;
            glUniform3f(sGrass.swap, swap, away ? 1.0f : 0.0f, shown->farDensity);
            glUniform3f(sGrass.swapBand, away ? GrassSwap::kFarStarts : GrassSwap::kNearShrinks,
                        away ? GrassSwap::kFarWhole : GrassSwap::kNearGone, GrassSwap::kSpread);
            const float same[3] = { 1.0f, 1.0f, 1.0f };
            glUniform3fv(sGrass.farMatch, 1, away ? shown->farMatch : same);
            if (shape.picture >= 0) {
                const GrassPicture& picture = field.pictures[shape.picture];
                glBindTexture(GL_TEXTURE_2D, sGrass.pictures[shape.picture]);
                glUniform2f(sGrass.pictureSize, (float)picture.width, (float)picture.height);
            } else {
                glUniform2f(sGrass.pictureSize, 0.0f, 0.0f);
            }
        }
        glDrawElementsInstanced(GL_TRIANGLES, (GLsizei)shape.count, GL_UNSIGNED_INT,
                                (const void*)(shape.first * sizeof(uint32_t)), (GLsizei)copies);
    };
    for (const GrassRange& range : frame.ranges) {
        const GrassCell& cell = field.cells[range.cell];
        const GrassPlant& plant = field.plants[cell.plant];
        if (&plant != shown) {
            shown = &plant;
            glUniform1f(sGrass.rootBlend, plant.rootBlend);
            glUniform3fv(sGrass.plantColor, 1, plant.color);
            glUniform2f(sGrass.loose, field.windLoose, plant.top);
            glUniform4f(sGrass.eye, frame.eye[0], frame.eye[1], frame.eye[2], frame.nearEnd * plant.further);
            glUniform4f(sGrass.light, frame.light[0], frame.light[1], frame.light[2], frame.farEnd * plant.further);
        }
        BindGrassCell(range.cell, cell);
        const float swap = FarShapeFrom(plant, frame);
        if (range.close) {
            draw(plant.shape, swap, false, range.copies);
        }
        if (range.away) {
            draw(plant.farShape, swap, true, range.farCopies);
        }
    }
}

void GfxRenderingAPIOGL::DrawGrassGround(const GrassField& field, const GrassFrame& frame) {
    if (sGrassGround.tried && sGrassGround.program == 0) {
        return;
    }
    const SavedState saved;
    if (!sGrassGround.tried && !InitGrassGround()) {
        fprintf(stderr, "[effects] the ground under painted grass is disabled: setup failed\n");
        return;
    }
    glBindVertexArray(sGrassGround.vao);
    if (sGrassGround.generation != field.generation) {
        UploadGrassGround(field);
    }
    glEnable(GL_SCISSOR_TEST);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDepthFunc(GL_LEQUAL);
    // The alpha that's there says how the ground is lit (Shading.h): it stays.
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    const GLuint program = sGrassGround.program;
    glUseProgram(program);
    const auto at = [program](const char* name) { return glGetUniformLocation(program, name); };
    glUniformMatrix4fv(at("uMatrix"), 1, GL_FALSE, &frame.matrix[0][0]);
    glUniform4fv(at("uDepthRow"), 1, frame.depthRow);
    glUniform2f(at("uFog"), frame.fogMul, frame.fogOffset);
    glUniform3fv(at("uFogColor"), 1, frame.fogColor);
    glUniform1f(at("uContrast"), field.contrast);
    glUniform1f(at("uSaturation"), field.saturation);
    glUniform4fv(at("uWind"), 1, frame.wind);
    glUniform1f(at("uTime"), frame.time);
    glUniform3fv(at("uCelLit"), 1, field.celLit);
    glUniform3fv(at("uCelDark"), 1, field.celDark);
    glUniform3fv(at("uCelSun"), 1, field.celSun);
    glUniform3f(at("uCel"), field.celEdge, field.celSoft, field.cel ? 1.0f : 0.0f);
    for (size_t i = 0; i < sGrassGround.parts.size(); i++) {
        const GrassPlant& plant = field.plants[i];
        glUniform4f(at("uEye"), frame.eye[0], frame.eye[1], frame.eye[2], frame.nearEnd * plant.further);
        glUniform4f(at("uLight"), frame.light[0], frame.light[1], frame.light[2], frame.farEnd * plant.further);
        const float size = (plant.smallest + plant.largest) * 0.5f;
        const float plants = plant.density / 10000.0f * size * size;
        glUniform3fv(at("uPlant"), 1, plant.color);
        glUniform3f(at("uCover"), plants * plant.side, plants * plant.above, plant.variation);
        glDrawArrays(GL_TRIANGLES, sGrassGround.parts[i].first, sGrassGround.parts[i].count);
    }
}

// ---- Water (Water.h) ----

namespace {

const char* kWaterVs = POSTFX_GLSL_VERSION R"GLSL(
in vec3 aCorner;
in vec3 aStrip;
uniform mat4 uMatrix;
uniform vec4 uDepthRow;
uniform vec3 uEye;
uniform vec2 uFog;
uniform float uLift; // how far the water drawn in Blender is raised where waves may run up the sand
out vec3 vPos;
out float vFog;
out vec3 vStrip;
out float vSurface;
void main() {
    // Raised, so it's in front of the sand the waves run up; the fragment shader finds the surface itself.
    // Never as high as the eye, or it couldn't be seen from just above the water; and not from under it.
    vPos = aCorner + vec3(0.0, aStrip.z < -0.5 ? min(uLift * aStrip.x, max(uEye.y - aCorner.y, 0.0) * 0.5) : 0.0, 0.0);
    vSurface = aCorner.y;
    vStrip = aStrip;
    vec4 pos = vec4(mix(vPos, uEye, 0.0005), 1.0);
    gl_Position = uMatrix * pos;
    vFog = clamp(dot(uDepthRow, pos) / max(gl_Position.w, 0.001) * uFog.x + uFog.y, 0.0, 1.0);
}
)GLSL";

const char* kWaterFs = POSTFX_GLSL_VERSION R"GLSL(
in vec3 vPos;
in float vFog;
in vec3 vStrip;
uniform mat4 uMatrix;
uniform vec3 uEye;
uniform vec2 uDepth;
uniform vec4 uView;   // the viewport
uniform vec2 uScreen; // the framebuffer
uniform sampler2D uPicture;
uniform sampler2D uBehind;
uniform sampler2D uClear;   // the picture before the game drew its water, the same for all of it in a picture
uniform vec4 uDepthRow;
uniform vec2 uFog;
uniform sampler2D uTypical; // the colour of the game's water, on average
uniform float uPainted;
uniform vec4 uFalls[24]; // where waterfalls come down, and from how high
uniform float uUnder; // how far under water the eye is (less than 0: above it)
uniform float uWithin; // 1: colouring all that's seen through the water the eye is in
uniform float uErase; // 1: putting back the ground where the game drew water outside the water drawn in Blender
in float vSurface;
uniform int uFallCount;
uniform sampler2D uRocks; // how near the rocks are, for the height of water each of its colours is for
uniform vec4 uRocksAt;     // where that map starts, and 1 / how wide it is
uniform vec4 uRocksHigh;
uniform vec4 uRings[32]; // rings spreading over the water: where, and how wide
uniform float uRingStrong[32];
uniform int uRingCount;
uniform float uSolid; // 1: the game hides the ground under it, so nobody knows how deep it is
uniform float uTropical; // 0 or 1: bright and turquoise, as by a warm beach
uniform float uPoison;   // 0..1: deep purple
uniform float uWaves;    // 0 or 1: waves wash up the shore
uniform vec2 uWind;
uniform float uTime;
uniform vec4 uLook; // darkness, ripples, reflections, foam
uniform vec4 uSun;  // its colour; how strongly it glints
uniform vec3 uToSun;
uniform vec3 uLight;
uniform vec3 uZenith;
uniform vec3 uHorizon;
out vec4 oColor;

float chance(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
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
float swash(vec2 at, out float highest) {
    float rest = 0.5 + 2.0 * hills(at / 60.0 + uTime * 0.03).x;
    vec2 a = waves(at, 0.11, 3.0), b = waves(at, 0.071, 11.0);
    highest = min((rest + max(a.y, b.y)) * 0.4 - 4.0, 0.0);
    return min((rest + max(a.x, b.x)) * 0.4 - 4.0, 0.0);
}
vec3 white() {
    return min(mix(uLight, vec3(dot(uLight, vec3(0.34))), 0.75 - 0.6 * smoothstep(0.0, 0.12, uLight.b - uLight.r)), vec3(1.0));
}
// Foam on something: white in this light, and always clearly brighter than what it lies on.
vec3 foamOn(vec3 ground) {
    vec3 light = white();
    return min(max(light, light / max(max(light.r, max(light.g, light.b)), 0.01) * dot(ground, vec3(0.299, 0.587, 0.114)) * 2.1),
               vec3(1.0));
}
// The colour of the game's water, as far as it was seen yet.
vec3 typicalColour() {
    vec4 seen = texture(uTypical, vec2(0.5));
    return seen.rgb + (1.0 - clamp(seen.a, 0.0, 1.0)) * white() * mix(vec3(0.18, 0.32, 0.36), vec3(0.14, 0.42, 0.44), uTropical);
}
// What lies under that much water.
vec3 throughWater(vec3 under, float deep) {
    vec3 typical = typicalColour();
    // The average of poison's swirls is greyer than they look.
    typical = mix(typical, max(mix(vec3(dot(typical, vec3(0.34))), typical, 1.8), vec3(0.0)), uPoison);
    // Water that isn't blue or green is murky, and stays so: mud, poison.
    float murky = 1.0 - smoothstep(0.02, 0.10, max(typical.g, typical.b) - typical.r);
    murky = max(murky, smoothstep(0.0, 0.06, typical.r - typical.g));
    vec3 through = exp(-deep * (1.0 + 3.0 * murky) * (0.004 + uLook.x * mix(0.05, 0.03, uTropical)) *
                       mix(vec3(1.25, 0.85, 0.75), vec3(2.6, 0.6, 0.75), uTropical));
    vec3 color = under * mix(vec3(1.0), typical / max(max(typical.r, max(typical.g, typical.b)), 0.01),
                                               0.5 * (1.0 - through));
    float far = 1.0 - exp(-deep * uLook.x * 0.012);
    vec3 body = mix(vec3(0.42, 0.60, 0.70), mix(vec3(0.35, 1.0, 0.86), vec3(0.12, 0.62, 0.66), far), uTropical);
    body = mix(body, vec3(mix(0.62, 0.85, uPoison)), murky * (1.0 - uTropical));
    color = mix(typical * mix(vec3(0.8), body, min(uLook.x * 1.6, 1.0)), color, through);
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
    float d = texture(uBehind, uv).r;
    return d > 0.99999 ? 1e6 : uDepth.y / min(d * 2.0 - 1.0 - uDepth.x, -1e-9);
}
vec3 onScreen(vec3 p) { // where, and how far away
    vec4 clip = uMatrix * vec4(p, 1.0);
    return vec3((uView.xy + (clip.xy / clip.w * 0.5 + 0.5) * uView.zw) / uScreen, clip.w);
}
float inside(vec2 uv) { // 0 at the edge of the screen
    vec2 edge = min(uv, 1.0 - uv);
    return smoothstep(0.0, 0.08, min(edge.x, edge.y));
}

// What the water mirrors in direction r. a: whether that's scenery, which hides the sun.
vec4 mirrored(vec3 from, vec3 r) {
    vec3 sky = mix(uHorizon, uZenith, sqrt(clamp(r.y, 0.0, 1.0)));
    vec4 far = uMatrix * vec4(r, 0.0);
    if (far.w > 0.001) {
        vec2 uv = (uView.xy + (far.xy / far.w * 0.5 + 0.5) * uView.zw) / uScreen;
        if (behind(uv) > 1e5) {
            sky = mix(sky, texture(uPicture, uv).rgb, inside(uv));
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
            return vec4(mix(sky, texture(uPicture, q.xy).rgb, sure), sure);
        }
        before = at;
        at *= 1.28;
    }
    return vec4(sky, 0.0);
}

// How much of the lens is in the water where this pixel looks through it: near the surface the water comes up the
// picture, instead of being all there from one moment to the next.
float lens(vec3 to) {
    float ahead = length(to) / max((uMatrix * vec4(uEye + to, 1.0)).w, 0.001); // of one step into the picture
    vec3 p = to / max(length(to), 0.001) * ahead * 14.0;
    float wave = (hills((uEye + p * 3.0).xz / 22.0 + uTime * 0.5).x - 0.5) * 2.5;
    return smoothstep(-1.4, 1.4, uUnder - p.y + wave);
}
// The ground as seen through that much water: the deeper, the softer, so shadows on it lose their hard edges.
vec3 belowWater(vec3 P, vec2 uv, float deep, float away) {
    vec3 sum = texture(uClear, uv).rgb;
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
        sum += texture(uClear, to).rgb * counts;
        all += counts;
    }
    return sum / all;
}
// How near rocks and walls in the water are: 1 right at one. From a map of where they are, so it's the same from everywhere.
float rocks(vec3 P) {
    vec4 near = texture(uRocks, (P.xz - uRocksAt.xy) * uRocksAt.zw);
    return dot(near, step(abs(uRocksHigh - P.y), vec4(12.0)));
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
    vec3 above = throughWater(texture(uClear, uv).rgb, 12.0) + white() * 0.04;
    float through = smoothstep(0.10, 0.75, to.y - dot(slope, to.xz) * 1.5);
    // Hardly anything shows at a flat angle, or a waterfall would end in a hard white edge where the surface does.
    vec3 color = mix(mirror, above, 0.06 + 0.87 * through);
    color = mix(color, throughWater(white() * 0.6, 200.0), 1.0 - exp(-far / 1500.0));
    float fog = clamp(dot(uDepthRow, vec4(P, 1.0)) / max(seen.z, 0.001) * uFog.x + uFog.y, 0.0, 1.0);
    color = mix(texture(uPicture, here).rgb, color, 1.0 - fog);
    // Where the lens is still above water the game's own water goes too, or it would colour all of that.
    oColor = vec4(uUnder > -500.0 ? mix(texture(uClear, here).rgb, color, lens(P - uEye)) : color, 1.0);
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
    float way = min(behind(here), 4000.0) * length(to) / max((uMatrix * vec4(vPos, 1.0)).w, 0.001);
    oColor = vec4(within(texture(uPicture, here).rgb, to, way), lens(to));
}

void main() {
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
            discard;
        }
        fromBelow(P);
        return;
    }
    if (uErase > 0.5) {
        // The game's own water, outside the water drawn in Blender: the ground as it was before it.
        oColor = vec4(texture(uClear, gl_FragCoord.xy / uScreen).rgb, 1.0);
        return;
    }
    // Everything here depends only on where it is in the world, never on which triangle draws it: the game's own
    // and the strips past its edges give the same colour where they meet, so no edge of theirs can show.
    vec2 here = gl_FragCoord.xy / uScreen;
    vec3 picture = texture(uPicture, here).rgb;
    vec3 clear = texture(uClear, here).rgb;
    vec4 seen = uMatrix * vec4(P, 1.0);
    float fog = clamp(dot(uDepthRow, vec4(P, 1.0)) / max(seen.w, 0.001) * uFog.x + uFog.y, 0.0, 1.0);
    float away = (uMatrix * vec4(P, 1.0)).w;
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
            discard;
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
    for (int i = 0; i < uRingCount; i++) {
        vec2 off = at - uRings[i].xz;
        float far = length(off), part = far / max(uRings[i].w, 0.1);
        if (part < 1.05 && abs(P.y - uRings[i].y) < 20.0) {
            float bend = (hills(off / 9.0 + float(i) * 5.0).x - 0.5) * 0.06, high = 0.0, tips = 0.0;
            for (int k = 0; k < 3; k++) {
                float from = (part + bend - 0.92 + float(k) * 0.2) / 0.035;
                float ridge = exp(-from * from) * (1.0 - float(k) * 0.25);
                high += ridge;
                tips -= ridge * from;
            }
            float much = uRingStrong[i] * smoothstep(0.0, 1.5, shallow);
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
    vec2 dir = vec2(0.0);
    for (int i = 0; i < uFallCount; i++) {
        vec2 off = P.xz - uFalls[i].xz;
        float off2d = length(off), d = off2d + abs(P.y - uFalls[i].y) * 4.0;
        float counts = exp(-d / 90.0);
        fall = min(fall, d);
        // Only the pool it falls into, not the water that pool spills into.
        tall = min(tall, uFalls[i].w > 200.0 ? off2d + max(abs(P.y - uFalls[i].y) - 12.0, 0.0) * 200.0 : 1e6);
        dir += off / max(off2d, 20.0) * counts;
        all += counts;
    }
    dir /= max(all, 1e-12);
    deep = mix(clamp(deep + max(shallow, 0.0) - max(under, 0.0) * mix(12.0, 1.0, beach), 0.0, 3000.0), 150.0, uSolid);
    // The pool under a tall waterfall is kept clear by the fresh water: its bottom shows, however deep.
    float fresh = 1.0 - smoothstep(900.0, 1800.0, tall);
    // Not so clear that what swims in it looks as if it weren't in the water at all.
    float tints = min(deep, mix(deep, deep * 0.006 + 8.0 * (1.0 - exp(-deep / 25.0)), fresh));
    vec3 color = throughWater(uSolid < 0.5 ? belowWater(P, uv, deep * mix(1.0, 0.002, fresh), away) : texture(uClear, uv).rgb, tints);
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
        for (int i = 0; i < uFallCount; i++) {
            vec2 to = uFalls[i].xz - P.xz;
            float t = dot(to, r.xz) / max(dot(r.xz, r.xz), 1e-4), up = P.y + r.y * t;
            if (uFalls[i].w > 200.0 && t > 0.0) {
                bright = max(bright, (1.0 - smoothstep(60.0, 190.0, length(to - r.xz * t))) *
                                         (1.0 - smoothstep(0.7, 1.0, (up - uFalls[i].y) / uFalls[i].w)));
            }
        }
        mirror.rgb = mix(mirror.rgb, white() * vec3(0.72, 0.95, 0.97), bright * 0.85);
        color = mix(color, mirror.rgb, clamp(shows, 0.0, 0.95));
        // Sparkles with a crisp edge, in a soft shine. The smallest ripples only matter here: they break the sun up.
        vec2 fine = (ripple(at, 8.5, 1.1, 10.0, grain) + ripple(at, 4.7, -0.2, 8.0, grain)) * uLook.y * 0.3;
        vec3 rough = reflect(-look, normalize(normal + vec3(-fine.x, 0.0, -fine.y)));
        float sun = max(dot(r, uToSun), 0.0);
        float sparkle = smoothstep(0.988, 0.992, dot(rough, uToSun)) + pow(sun, 40.0) * 0.1;
        color += mix(uSun.rgb, vec3(dot(uSun.rgb, vec3(0.34))), 0.3) * uSun.a * sparkle * (1.0 - mirror.a) *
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
            vec2 c = P.xz - dir * age * 42.0 + vec2(chance(vec2(floor(turn), k)), chance(vec2(k, floor(turn)))) * 900.0;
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

const char* kWaterTypicalFs = POSTFX_GLSL_VERSION R"GLSL(
in float vFog;
uniform sampler2D uPicture;
uniform sampler2D uClear;
uniform float uSolid;
out vec4 oColor;
void main() {
    vec2 uv = gl_FragCoord.xy / 64.0;
    vec3 water = texture(uPicture, uv).rgb;
    float counts = max(smoothstep(0.03, 0.15, distance(water, texture(uClear, uv).rgb)), uSolid) * step(vFog, 0.5);
    oColor = vec4(water * counts, counts);
}
)GLSL";

const char* kWaterSmoothFs = POSTFX_GLSL_VERSION R"GLSL(
in vec2 vUv;
uniform sampler2D uPicture;
uniform float uPass;
out vec4 oColor;
void main() {
    vec4 all = textureLod(uPicture, vec2(0.5), 6.0);
    oColor = vec4(all.rgb / max(all.a, 0.0001), all.a > 0.002 ? uPass : 0.0);
}
)GLSL";

struct WaterGl {
    bool tried = false;
    GLuint program = 0, vao = 0, vbo = 0;
    GLuint typicalProgram = 0, smoothProgram = 0;
    GLuint clear = 0;             // the picture without water, before the first water of a picture
    GLuint rocks = 0;             // where the rocks in the water are (WaterField::Rocks)
    int rocksVersion = -1;
    GLuint now = 0;               // the picture just before water laid later in the same picture
    GLuint few = 0, typical = 0;  // the water in 64 x 64 points, and its average colour over the last moments
    int width = 0, height = 0;
    unsigned int frame = 0;
};
WaterGl sWater;

GLuint LinkWater(const char* vertex, const char* fragment) {
    const GLuint vs = Compile(GL_VERTEX_SHADER, vertex), fs = Compile(GL_FRAGMENT_SHADER, fragment);
    if (vs == 0 || fs == 0) {
        return 0;
    }
    const GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glBindAttribLocation(program, 0, "aCorner");
    glBindAttribLocation(program, 1, "aStrip");
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    return ok ? program : 0;
}

bool InitWater() {
    sWater.tried = true;
    sWater.typicalProgram = LinkWater(kWaterVs, kWaterTypicalFs);
    sWater.smoothProgram = LinkWater(kPostFxVs, kWaterSmoothFs);
    const GLuint program = LinkWater(kWaterVs, kWaterFs);
    if (program == 0 || sWater.typicalProgram == 0 || sWater.smoothProgram == 0) {
        return false;
    }
    glGenVertexArrays(1, &sWater.vao);
    glGenBuffers(1, &sWater.vbo);
    glBindVertexArray(sWater.vao);
    glBindBuffer(GL_ARRAY_BUFFER, sWater.vbo);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(WaterFrame::Corner), nullptr);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(WaterFrame::Corner),
                          (const void*)offsetof(WaterFrame::Corner, strip));
    glEnableVertexAttribArray(1);
    glActiveTexture(GL_TEXTURE0);
    for (GLuint* tex : { &sWater.few, &sWater.typical }) {
        const int size = tex == &sWater.few ? 64 : 1;
        glGenTextures(1, tex);
        glBindTexture(GL_TEXTURE_2D, *tex);
        const std::vector<float> nothing(size * size * 4, 0.0f);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, size, size, 0, GL_RGBA, GL_FLOAT, nothing.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, size > 1 ? GL_NEAREST_MIPMAP_NEAREST : GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    glUseProgram(program);
    const char* names[5] = { "uPicture", "uBehind", "uClear", "uTypical", "uRocks" };
    for (int i = 0; i < 5; i++) {
        glUniform1i(glGetUniformLocation(program, names[i]), i);
    }
    glUseProgram(sWater.typicalProgram);
    glUniform1i(glGetUniformLocation(sWater.typicalProgram, "uClear"), 2);
    sWater.program = program;
    return true;
}

// The colour of the game's water. It changes slowly, so the Artist Hub's doesn't flicker as the camera turns.
void FindTypicalWater(const WaterFrame& frame) {
    glActiveTexture(GL_TEXTURE0);
    glBindFramebuffer(GL_FRAMEBUFFER, sFx.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sWater.few, 0);
    glViewport(0, 0, 64, 64);
    const GLfloat none[4] = {};
    glClearBufferfv(GL_COLOR, 0, none);
    glUseProgram(sWater.typicalProgram);
    glUniformMatrix4fv(glGetUniformLocation(sWater.typicalProgram, "uMatrix"), 1, GL_FALSE, &frame.matrix[0][0]);
    glUniform4fv(glGetUniformLocation(sWater.typicalProgram, "uDepthRow"), 1, frame.depthRow);
    glUniform3fv(glGetUniformLocation(sWater.typicalProgram, "uEye"), 1, frame.eye);
    glUniform2f(glGetUniformLocation(sWater.typicalProgram, "uFog"), frame.fogMul, frame.fogOffset);
    glUniform1f(glGetUniformLocation(sWater.typicalProgram, "uSolid"), frame.solid ? 1.0f : 0.0f);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, sWater.clear);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, sFx.picture);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)frame.corners.size());
    glBindTexture(GL_TEXTURE_2D, sWater.few);
    glGenerateMipmap(GL_TEXTURE_2D);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sWater.typical, 0);
    glViewport(0, 0, 1, 1);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA); // alpha: how much was seen
    glUseProgram(sWater.smoothProgram);
    // Right away when water comes into view again after a while, such as in a new place.
    const unsigned int now = GetPostFxSettings().worldFrame;
    glUniform1f(glGetUniformLocation(sWater.smoothProgram, "uPass"), now - sWater.frame > 10 ? 1.0f : 0.04f);
    sWater.frame = now;
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_BLEND);
}

} // namespace

bool GfxRenderingAPIOGL::PrepareWater(int fbId, bool first) {
    const FramebufferOGL& fb = mFrameBuffers[fbId];
    if (fb.fbo == 0 || !fb.has_depth_buffer || fb.msaa_level > 1 || (sWater.tried && sWater.program == 0) || !Ready()) {
        return false;
    }
    const SavedState saved;
    const int w = (int)fb.width, h = (int)fb.height;
    if (first) {
        CopyDepth(fb.fbo, w, h);
    }
    if (sWater.width != w || sWater.height != h) {
        MakeTexture(sWater.clear, w, h);
        MakeTexture(sWater.now, w, h);
        sWater.width = w;
        sWater.height = h;
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fb.fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, sFx.fbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, first ? sWater.clear : sWater.now,
                           0);
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    return true;
}

namespace {

// A triangle that fills the view, a little in front of the camera.
void DrawWithinWater(const WaterFrame& frame) {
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
        return;
    }
    std::vector<WaterFrame::Corner> corners;
    for (const auto& [x, y] : { std::pair{ -1.0f, -1.0f }, { 3.0f, -1.0f }, { -1.0f, 3.0f } }) {
        WaterFrame::Corner corner{};
        for (int c = 0; c < 3; c++) {
            corner.pos[c] = frame.eye[c] + 100.0f * (inverse[0][c] * x + inverse[1][c] * y + inverse[2][c]) / size;
        }
        corners.push_back(corner);
    }
    glDisable(GL_DEPTH_TEST);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(corners.size() * sizeof(WaterFrame::Corner)), corners.data(), GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)corners.size());
    glEnable(GL_DEPTH_TEST);
}

// Water drawn in Blender. The first time in a picture the whole shape (stencil 0x80 where it shows); each time the
// game's own water of that moment is marked (0x01) and put back to the ground outside the shape, and where it was
// drawn over the shape, the shape goes there again.
template <typename At> void DrawWaterShape(const WaterField& field, const WaterFrame& frame, const At& at) {
    static std::vector<WaterFrame::Corner> shape;
    shape.resize(field.shape.size());
    for (size_t i = 0; i < shape.size(); i++) {
        const auto& corner = field.shape[i];
        shape[i] = { { corner[0], corner[1], corner[2] }, { corner[3], 0.0f, -1.0f } };
    }
    const auto upload = [](const std::vector<WaterFrame::Corner>& corners) {
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(corners.size() * sizeof(WaterFrame::Corner)), corners.data(),
                     GL_STREAM_DRAW);
    };
    // As high as the waves run up the sand (swash in kWaterFs), where they may.
    glUniform1f(at("uLift"), field.waves ? 18.0f : 0.0f);
    glEnable(GL_STENCIL_TEST);
    glEnable(GL_DEPTH_TEST);
    glStencilMask(frame.layer == 0 ? 0xFF : 0x01);
    glClearStencil(0);
    glClear(GL_STENCIL_BUFFER_BIT);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    if (frame.layer == 0) {
        glStencilMask(0x80);
        glStencilFunc(GL_ALWAYS, 0x80, 0x80);
        upload(shape);
        glDrawArrays(GL_TRIANGLES, 0, (GLsizei)shape.size());
    }
    if (!frame.corners.empty()) {
        upload(frame.corners);
        glUniform1f(at("uErase"), 1.0f);
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        glStencilMask(0x01);
        glStencilFunc(GL_ALWAYS, 0x01, 0x01);
        glDrawArrays(GL_TRIANGLES, 0, (GLsizei)frame.corners.size());
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
        glStencilMask(0x00);
        glStencilFunc(GL_EQUAL, 0x01, 0x81);
        if (frame.layer > 0) {
            glActiveTexture(GL_TEXTURE2);
            glBindTexture(GL_TEXTURE_2D, sWater.now);
        }
        glDrawArrays(GL_TRIANGLES, 0, (GLsizei)frame.corners.size());
        glUniform1f(at("uErase"), 0.0f);
        if (frame.layer > 0) {
            glActiveTexture(GL_TEXTURE2);
            glBindTexture(GL_TEXTURE_2D, sWater.clear);
            glStencilFunc(GL_EQUAL, 0x81, 0x81);
            upload(shape);
            glDrawArrays(GL_TRIANGLES, 0, (GLsizei)shape.size());
        }
    }
    glStencilMask(0xFF);
    glDisable(GL_STENCIL_TEST);
}

// Binds the map of the rocks in the water, handing it over again when the game made another.
void BindRocks(const WaterField::Rocks& rocks) {
    if (sWater.rocks == 0) {
        glGenTextures(1, &sWater.rocks);
    }
    glBindTexture(GL_TEXTURE_2D, sWater.rocks);
    if (sWater.rocksVersion == rocks.version) {
        return;
    }
    sWater.rocksVersion = rocks.version;
    const uint8_t none[4] = { 0, 0, 0, 0 };
    const bool any = !rocks.closeness.empty();
    GLint row;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &row);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, any ? rocks.width : 1, any ? rocks.height : 1, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, any ? rocks.closeness.data() : none);
    glPixelStorei(GL_UNPACK_ALIGNMENT, row);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

} // namespace

void GfxRenderingAPIOGL::DrawWater(int fbId, const WaterField& field, const WaterFrame& frame) {
    const FramebufferOGL& fb = mFrameBuffers[fbId];
    GLint view[4];
    glGetIntegerv(GL_VIEWPORT, view);
    const SavedState saved;
    if (!sWater.tried && !InitWater()) {
        fprintf(stderr, "[effects] water disabled: setup failed\n");
        return;
    }
    CopyPicture(fb.fbo, (int)fb.width, (int)fb.height);
    glBindVertexArray(sWater.vao);
    glBindBuffer(GL_ARRAY_BUFFER, sWater.vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(frame.corners.size() * sizeof(WaterFrame::Corner)), frame.corners.data(),
                 GL_STREAM_DRAW);
    if (frame.layer == 0) {
        FindTypicalWater(frame); // once a picture, or water laid later in it looks different
    }
    glBindFramebuffer(GL_FRAMEBUFFER, fb.fbo);
    glViewport(view[0], view[1], view[2], view[3]);
    glEnable(GL_SCISSOR_TEST);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDepthFunc(GL_LEQUAL);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, sFx.picture);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, sFx.depth);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, sWater.clear);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, sWater.typical);
    glActiveTexture(GL_TEXTURE4);
    BindRocks(field.rocks);
    const GLuint program = sWater.program;
    glUseProgram(program);
    const auto at = [program](const char* name) { return glGetUniformLocation(program, name); };
    glUniformMatrix4fv(at("uMatrix"), 1, GL_FALSE, &frame.matrix[0][0]);
    glUniform4fv(at("uDepthRow"), 1, frame.depthRow);
    glUniform3fv(at("uEye"), 1, frame.eye);
    glUniform2f(at("uFog"), frame.fogMul, frame.fogOffset);
    glUniform2fv(at("uDepth"), 1, frame.depth);
    glUniform4f(at("uView"), (float)view[0], (float)view[1], (float)view[2], (float)view[3]);
    glUniform2f(at("uScreen"), (float)fb.width, (float)fb.height);
    glUniform2fv(at("uWind"), 1, field.wind);
    glUniform1f(at("uTime"), frame.time);
    glUniform1f(at("uPainted"), field.painted);
    glUniform1f(at("uSolid"), frame.solid ? 1.0f : 0.0f);
    glUniform1f(at("uTropical"), field.tropical ? 1.0f : 0.0f);
    glUniform1f(at("uPoison"), field.poison);
    glUniform1f(at("uWaves"), field.waves ? 1.0f : 0.0f);
    const WaterField::Rocks& rocks = field.rocks;
    glUniform4f(at("uRocksAt"), rocks.left, rocks.back, 1.0f / (rocks.size * std::max(rocks.width, 1)),
                1.0f / (rocks.size * std::max(rocks.height, 1)));
    glUniform4fv(at("uRocksHigh"), 1, rocks.surfaces);
    glUniform4f(at("uLook"), field.darkness, field.ripples, field.reflections, field.foam);
    glUniform4f(at("uSun"), field.sun[0], field.sun[1], field.sun[2], field.glints * 2.0f);
    glUniform3fv(at("uToSun"), 1, field.toSun);
    glUniform3fv(at("uLight"), 1, field.light);
    glUniform3fv(at("uZenith"), 1, field.zenith);
    glUniform3fv(at("uHorizon"), 1, field.horizon);
    float falls[WaterFrame::kFalls][4];
    for (size_t i = 0; i < frame.falls.size(); i++) {
        std::copy(frame.falls[i].begin(), frame.falls[i].end(), falls[i]);
    }
    glUniform1i(at("uFallCount"), (GLint)frame.falls.size());
    if (!frame.falls.empty()) {
        glUniform4fv(at("uFalls"), (GLsizei)frame.falls.size(), &falls[0][0]);
    }
    // The game moves them on 20 times a second; in between they go on from where they were.
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    float rings[WaterField::kRings][4], strong[WaterField::kRings];
    GLsizei ringCount = 0;
    for (const WaterField::Ring& ring : field.rings) {
        if (now - ring.since < 0.3 && ringCount < (GLsizei)WaterField::kRings) {
            const float t = std::clamp((float)(now - ring.since) * 20.0f, 0.0f, 1.0f);
            std::copy(ring.pos, ring.pos + 3, rings[ringCount]);
            rings[ringCount][3] = ring.wide[0] + (ring.wide[1] - ring.wide[0]) * t;
            strong[ringCount++] = ring.strong[0] + (ring.strong[1] - ring.strong[0]) * t;
        }
    }
    glUniform1i(at("uRingCount"), field.waves ? ringCount : 0);
    if (ringCount > 0) {
        glUniform4fv(at("uRings"), ringCount, &rings[0][0]);
        glUniform1fv(at("uRingStrong"), ringCount, strong);
    }
    glUniform1f(at("uErase"), 0.0f);
    glUniform1f(at("uLift"), 0.0f);
    glUniform1f(at("uUnder"), frame.under);
    glUniform1f(at("uWithin"), 0.0f);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    const auto within = [&]() {
        glUniform1f(at("uWithin"), 1.0f);
        DrawWithinWater(frame);
        glUniform1f(at("uWithin"), 0.0f);
    };
    if (frame.under > 0.0f && frame.layer == 0) {
        within(); // the surface is further than all of it
    }
    // From just above, over the surface: the lower part of the picture is in the water first.
    const bool dips = frame.layer == 0 && frame.under <= 0.0f && frame.under > -20.0f;
    if (frame.custom) {
        DrawWaterShape(field, frame, at);
        if (dips) {
            within();
        }
        return;
    }
    // All of it in one go: the game's own triangles first, then the strips past their edges. Each spot is drawn once
    // (stencil bit 1: this time), and all the water in a picture sees the ground as it was before the first of it
    // (bit 0x80: water was laid there before, so the picture there has it; the ground is sWater.clear). Where none
    // was, the ground is the picture just before this water, with whatever was drawn since the first.
    const std::vector<WaterFrame::Corner>& all = frame.shore.empty() ? frame.corners : frame.shore;
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(all.size() * sizeof(WaterFrame::Corner)), all.data(), GL_STREAM_DRAW);
    glEnable(GL_STENCIL_TEST);
    glStencilMask(frame.layer == 0 ? 0xFF : 0x7F);
    glClearStencil(0);
    glClear(GL_STENCIL_BUFFER_BIT);
    glStencilMask(0xFF);
    // The game's own behind what's in front of it; past its edges over everything, as the waves run up the sand.
    const auto draw = [&]() {
        glEnable(GL_DEPTH_TEST);
        glDrawArrays(GL_TRIANGLES, 0, (GLsizei)frame.corners.size());
        if (all.size() > frame.corners.size()) {
            glDisable(GL_DEPTH_TEST);
            glDrawArrays(GL_TRIANGLES, (GLint)frame.corners.size(), (GLsizei)(all.size() - frame.corners.size()));
        }
    };
    if (frame.layer > 0) {
        glStencilFunc(GL_EQUAL, 0x80, 0x81);
        glStencilOp(GL_KEEP, GL_KEEP, GL_INCR); // 0x80 -> 0x81
        draw();
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, sWater.now);
    }
    glStencilFunc(GL_EQUAL, 0x00, 0x81);
    glStencilOp(GL_KEEP, GL_KEEP, GL_INVERT); // 0 -> 0xFF
    draw();
    glDisable(GL_STENCIL_TEST);
    if (dips) {
        within();
    }
}

namespace {

// Water coming down: strands that stretch as they get faster, over a sheet that bulges with them.
#define FALL_GLSL R"GLSL(
uniform float uTime;
uniform float uHigh; // from its top to the water below
uniform float uWide;
float chance(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
float hills(vec2 p) {
    vec2 i = floor(p), f = p - i;
    vec2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    return mix(mix(chance(i), chance(i + vec2(1.0, 0.0)), u.x),
               mix(chance(i + vec2(0.0, 1.0)), chance(i + vec2(1.0, 1.0)), u.x), u.y);
}
// Strands `wide` across. since: how long it has been falling.
float strands(float across, float since, float wide, float often, float own) {
    across += (hills(vec2(since * 0.25 + own, across / 90.0)) - 0.5) * wide * 0.8;
    return hills(vec2(across / wide + own * 7.3, (since - uTime * 12.0) * often + own));
}
)GLSL"

const char* kFallVs = POSTFX_GLSL_VERSION FALL_GLSL R"GLSL(
in vec3 aCorner;
in vec3 aStrip;
uniform mat4 uMatrix;
uniform vec4 uDepthRow;
uniform vec3 uEye;
uniform vec2 uFog;
uniform vec2 uOut;
uniform float uBulge;
out vec3 vPos;
out float vFog;
out vec3 vStrip;
void main() {
    vStrip = aStrip;
    // Thicker in the middle, with lumps that come down with the water.
    float side = clamp(aStrip.x / max(uWide, 1.0) * 2.0 - 1.0, -1.0, 1.0);
    float lumps = strands(aStrip.x, aStrip.z, 46.0, 0.22, 1.0) * 0.6 + strands(aStrip.x, aStrip.z, 17.0, 0.34, 2.0) * 0.4;
    float far = uBulge * smoothstep(0.0, min(uHigh * 0.4, 200.0), aStrip.y) *
                (sqrt(max(1.0 - side * side, 0.0)) * 0.6 + (lumps - 0.3) * 1.2);
    vPos = aCorner + vec3(uOut.x, 0.0, uOut.y) * max(far, 0.0);
    vec4 pos = vec4(mix(vPos, uEye, 0.0005), 1.0);
    gl_Position = uMatrix * pos;
    vFog = clamp(dot(uDepthRow, pos) / max(gl_Position.w, 0.001) * uFog.x + uFog.y, 0.0, 1.0);
}
)GLSL";

const char* kFallFs = POSTFX_GLSL_VERSION FALL_GLSL R"GLSL(
in vec3 vPos;
in float vFog;
in vec3 vStrip;
uniform float uFoot; // the height of the water it lands in
uniform float uKind; // 0: falling water, 1: only its depth, 2: splashes, 3: the body of a low fall
uniform vec3 uEye;
uniform vec2 uOut;
uniform vec3 uLight;
uniform vec3 uFogColor;
uniform mat4 uMatrix;
uniform float uUnder; // how far under water the eye is (less than 0: above it)
out vec4 oColor;

// lens() in kWaterFs: the part of the picture that is under water shows no waterfall. Only the bit of it that reaches
// below the surface would be seen, as a bright band.
float lens(vec3 to) {
    if (uUnder < -20.0) {
        return 0.0;
    }
    float ahead = length(to) / max((uMatrix * vec4(uEye + to, 1.0)).w, 0.001);
    vec3 p = to / max(length(to), 0.001) * ahead * 14.0;
    float wave = (hills((uEye + p * 3.0).xz / 22.0 + uTime * 0.5) - 0.5) * 2.5;
    return smoothstep(-1.4, 1.4, uUnder - p.y + wave);
}

void main() {
    float dry = 1.0 - smoothstep(0.0, 0.6, lens(vPos - uEye)); // gone before the colour of the water is all there
    if (uKind > 0.5 && uKind < 1.5) {
        if (uUnder > 0.0 && dry > 0.0) {
            discard; // still above water there
        }
        oColor = vec4(0.0);
        return;
    }
    if (dry <= 0.0 || (uUnder > 0.0 && vPos.y < uFoot)) {
        discard;
    }
    vec3 white = min(mix(uLight, vec3(dot(uLight, vec3(0.34))), 0.75 - 0.6 * smoothstep(0.0, 0.12, uLight.b - uLight.r)) * 1.2, vec3(1.0));
    // The foam it lands in (white() in kWaterFs): it ends in just that colour, or there would be a line between them.
    vec3 foam = min(mix(uLight, vec3(dot(uLight, vec3(0.34))), 0.75 - 0.6 * smoothstep(0.0, 0.12, uLight.b - uLight.r)), vec3(1.0)) * 0.96;
    float above = vPos.y - uFoot, join = clamp(uHigh * 0.3, 8.0, 80.0);
    if (uKind > 1.5 && uKind < 2.5) {
        // A splash: thrown up, torn apart as it comes down.
        float own = floor((vStrip.x + 4.0) / 8.0), age = vStrip.z;
        vec2 p = vec2(vStrip.x - own * 8.0, vStrip.y);
        float torn = hills(p * 2.1 + own * 3.7 + vec2(0.0, -age * 1.5)) * 0.6 + hills(p * 5.3 + own * 1.3) * 0.4;
        float there = smoothstep(0.0, 0.35, 1.0 - length(p) - (1.0 - torn) * mix(0.5, 1.1, age));
        float shows = there * smoothstep(0.0, 0.12, age) * (1.0 - smoothstep(0.5, 1.0, age)) * 0.75 *
                      smoothstep(0.0, join * 0.8, above + (torn - 0.5) * join * 0.5);
        oColor = vec4(mix(mix(foam, white * mix(0.9, 1.0, torn), smoothstep(0.0, join * 1.5, above)), uFogColor, vFog), shows * dry);
        return;
    }
    float across = vStrip.x, fallen = vStrip.y, since = vStrip.z;
    float low = 1.0 - smoothstep(60.0, 250.0, uHigh);
    float broad = strands(across, since, 46.0, 0.22, 1.0), narrow = strands(across, since, 17.0, 0.34, 2.0);
    float fine = strands(across, since, 6.5, 0.45, 3.0), hair = strands(across, since, 2.6, 0.6, 6.0);
    float n = mix(broad * 0.40 + narrow * 0.35 + fine * 0.25, broad * 0.22 + narrow * 0.26 + fine * 0.28 + hair * 0.24, low);
    // More comes over some places of the edge than over others.
    float much = hills(vec2(across / 38.0, uTime * 0.07)) * 0.6 + hills(vec2(across / 13.0 + 9.0, uTime * 0.11)) * 0.4;
    // Rocks at the edge split it: less and less there, right down to the bare rock.
    float split = hills(vec2(across / 24.0 + 31.0, 2.5)) * 0.65 + hills(vec2(across / 8.0 + 57.0, 4.5)) * 0.35;
    float bare = (1.0 - smoothstep(0.25, 0.42, split + (narrow - 0.5) * 0.16)) * mix(0.35, 1.0, low);
    n += (much - 0.5) * 0.34 * low - bare * 0.22;
    float down = clamp(fallen / max(uHigh, 1.0), 0.0, 1.0);
    if (uKind > 2.5) {
        // Deep and dark where the strands part, lighter as it fills with air on its way down.
        vec3 deep = white * mix(vec3(0.13, 0.36, 0.40), vec3(0.42, 0.66, 0.70), smoothstep(0.15, 1.0, down + (n - 0.5) * 0.9));
        float lump = hills(vec2(across / 15.0, uTime * 1.1));
        deep = mix(foam, deep * (0.8 + 0.4 * narrow), smoothstep(0.0, join * 1.3, above - lump * join * 0.4));
        // Solid down to the water: the rock would show as a dark line.
        oColor = vec4(mix(deep, uFogColor, vFog), smoothstep(-19.0, -8.0, fallen) * dry);
        return;
    }
    float thick = smoothstep(0.30, 0.64, n + mix(-0.10, 0.10, down) * low);
    // Ragged at the sides, more so further down.
    float rag = strands(across * 0.2, since, 30.0, 0.35, 4.0) * 0.6 + strands(across * 0.5, since, 9.0, 0.8, 5.0) * 0.4;
    float most = (min(uWide * 0.16, 75.0) * smoothstep(0.0, 500.0, fallen) + 3.0);
    float sides = smoothstep(0.0, 2.0 + most * 0.45, min(across, uWide - across) - rag * most);
    vec3 color = white * mix(mix(vec3(0.60, 0.77, 0.82), vec3(0.50, 0.72, 0.76), low), vec3(1.0, 1.0, 0.985), thick);
    // Glassy where it bends over the top; white in strands that reach up unevenly; all spray at the foot.
    float begun = smoothstep(0.0, min(uHigh * 0.6, 90.0), fallen);
    float glass = 1.0 - smoothstep(0.0, 1.0, begun * 1.3 + (n - 0.5) * 2.0);
    color = mix(color, white * vec3(0.24, 0.52, 0.55), glass * 0.85);
    float foot = smoothstep(mix(0.8, 0.7, low), 1.0, down + (n - 0.5) * 0.3);
    color = mix(color, white, foot * 0.7);
    if (low > 0.0) {
        // Round: the strands have a lit and a shaded side, and the bend mirrors the sky where it is seen flat.
        float next = strands(across + 2.5, since, 17.0, 0.34, 2.0) * 0.5 + strands(across + 2.5, since, 6.5, 0.45, 3.0) * 0.5;
        float slope = clamp((next - narrow * 0.5 - fine * 0.5) * 3.0, -1.0, 1.0);
        float over = smoothstep(-30.0, uHigh * 0.7, fallen); // how far it has bent down
        vec3 up = normalize(vec3(uOut.x * over * 1.6, 1.0 - over * 0.8, uOut.y * over * 1.6) +
                            vec3(-uOut.y, 0.0, uOut.x) * slope * 0.6);
        vec3 eye = normalize(uEye - vPos);
        float flat0 = pow(1.0 - clamp(dot(up, eye), 0.0, 1.0), 4.0);
        color *= 1.0 + (slope * 0.22 + (up.y - 0.55) * 0.18) * low;
        color = mix(color, white * vec3(0.66, 0.82, 0.88), flat0 * 0.45 * glass * low);
    }
    // Thin water shows the rock behind it.
    float shows = mix(0.62 + 0.36 * thick, 0.30 + 0.66 * thick, low * (1.0 - foot));
    shows = mix(shows, 0.42 + 0.4 * thick, glass);
    // On its way to the edge it comes out of the pool, little by little. Nothing shows through at the edge itself:
    // the pool's surface ends there in a straight line, and so does the rock.
    float over = 1.0 - smoothstep(5.0, 15.0, fallen + (split - 0.5) * 8.0);
    float comes = smoothstep(-128.0, -45.0, fallen + (hills(vec2(across / 60.0, 7.0)) - 0.5) * 50.0 + (n - 0.5) * 30.0);
    shows = fallen < 0.0 ? mix(0.80, 0.98, smoothstep(-40.0, -10.0, fallen)) * comes : max(shows, 0.98 * over);
    float shore = 70.0 * (1.0 - smoothstep(-60.0, -8.0, fallen));
    shows *= shore > 0.5 ? smoothstep(0.0, shore, min(across, uWide - across) - (n - 0.4) * 20.0) : 1.0;
    float closes = mix(1.0, smoothstep(1.0, 0.55, fallen / max(uHigh, 1.0)), 0.6); // and joins up again below
    shows *= 1.0 - 0.85 * bare * closes * smoothstep(2.0, 12.0, fallen);
    shows *= sides;
    // It goes over into the foam, higher up here than there.
    float lump = hills(vec2(across / 15.0, uTime * 1.1)) * 0.6 + hills(vec2(across / 5.5, uTime * 2.3 + 8.0)) * 0.4;
    color = mix(foam, color, smoothstep(0.0, join * 1.6, above - lump * join * 0.5));
    shows *= smoothstep(0.0, join * (0.5 + lump), above - lump * join * 0.25);
    oColor = vec4(mix(color, uFogColor, vFog), shows * dry);
}
)GLSL";

GLuint sFallProgram = 0;
bool sFallTried = false;

} // namespace

bool GfxRenderingAPIOGL::DrawsWaterfalls(int fbId) {
    const FramebufferOGL& fb = mFrameBuffers[fbId];
    return fb.fbo != 0 && fb.has_depth_buffer && fb.msaa_level <= 1 && (!sFallTried || sFallProgram != 0);
}

void GfxRenderingAPIOGL::DrawWaterfalls(int fbId, const std::vector<Waterfall>& falls, const WaterField& field,
                                        const WaterFrame& water) {
    const FramebufferOGL& fb = mFrameBuffers[fbId];
    if (falls.empty() || !DrawsWaterfalls(fbId) || !Ready()) {
        return;
    }
    GLint view[4];
    glGetIntegerv(GL_VIEWPORT, view);
    const SavedState saved;
    if (!sFallTried) {
        sFallTried = true;
        if (sWater.tried || InitWater()) {
            sFallProgram = LinkWater(kFallVs, kFallFs);
        }
    }
    if (sFallProgram == 0 || sWater.vao == 0) {
        return;
    }
    const int w = (int)fb.width, h = (int)fb.height;
    CopyDepth(fb.fbo, w, h);
    glBindFramebuffer(GL_FRAMEBUFFER, fb.fbo);
    glViewport(view[0], view[1], view[2], view[3]);
    glEnable(GL_SCISSOR_TEST);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glBindVertexArray(sWater.vao);
    glBindBuffer(GL_ARRAY_BUFFER, sWater.vbo);
    glUseProgram(sFallProgram);
    const auto at = [](const char* name) { return glGetUniformLocation(sFallProgram, name); };
    glUniformMatrix4fv(at("uMatrix"), 1, GL_FALSE, &water.matrix[0][0]);
    glUniform4fv(at("uDepthRow"), 1, water.depthRow);
    glUniform3fv(at("uEye"), 1, water.eye);
    glUniform2f(at("uFog"), water.fogMul, water.fogOffset);
    glUniform3fv(at("uFogColor"), 1, water.fogColor);
    glUniform3fv(at("uLight"), 1, field.light);
    glUniform1f(at("uUnder"), water.under);
    const float time = fmodf(water.time, 1000.0f);
    glUniform1f(at("uTime"), time);
    glUniform1f(at("uBulge"), 0.0f);
    const auto draw = [](const std::vector<WaterFrame::Corner>& corners) {
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(corners.size() * sizeof(WaterFrame::Corner)), corners.data(),
                     GL_STREAM_DRAW);
        glDrawArrays(GL_TRIANGLES, 0, (GLsizei)corners.size());
    };
    // The surfaces hide what is below them, such as the drop past a pool's edge. Only while this is drawn.
    std::vector<WaterFrame::Corner> surfaces = water.corners;
    for (const auto& corner : field.shape) {
        surfaces.push_back({ { corner[0], corner[1], corner[2] } });
    }
    if (!surfaces.empty()) {
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        glDepthMask(GL_TRUE);
        glUniform1f(at("uKind"), 1.0f);
        draw(surfaces);
    }
    glDepthMask(GL_FALSE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    const auto chance = [](int n) {
        uint32_t h = (uint32_t)n * 2654435761u;
        h = (h ^ (h >> 15)) * 2246822519u;
        return (float)((h ^ (h >> 13)) & 0xFFFF) / 65536.0f;
    };
    for (const Waterfall& fall : falls) {
        const float high = fall.most[1] - fall.foot;
        glUniform1f(at("uKind"), 0.0f);
        glUniform1f(at("uHigh"), high);
        glUniform1f(at("uFoot"), fall.foot);
        glUniform1f(at("uWide"), fall.wide);
        glUniform2fv(at("uOut"), 1, fall.out);
        glUniform1f(at("uBulge"), std::clamp(high * 0.12f, 4.0f, 48.0f));
        if (!fall.body.empty()) {
            glUniform1f(at("uKind"), 3.0f);
            glUniform1f(at("uBulge"), 0.0f);
            glDepthMask(GL_TRUE);
            draw(fall.body);
            glDepthMask(GL_FALSE);
            glUniform1f(at("uKind"), 0.0f);
            glUniform1f(at("uBulge"), std::clamp(high * 0.12f, 4.0f, 48.0f));
        }
        draw(fall.corners);
        // Splashes all along where it comes down, each somewhere else every time.
        const float size = std::clamp(high * 0.22f, 9.0f, 60.0f);
        const int count = (int)std::clamp(fall.wide / size * 4.5f, 8.0f, 160.0f);
        std::vector<WaterFrame::Corner> splashes;
        for (int i = 0; i < count; i++) {
            const float lasts = (0.45f + 0.5f * chance(i * 7 + 1)) * (high < 200.0f ? 1.0f : 1.8f);
            const float turn = time / lasts + chance(i * 7 + 2);
            const int own = i * 131 + ((int)turn & 1023) * 977;
            const float age = turn - floorf(turn), t = std::clamp((i + chance(own + 3) * 5.0f - 2.0f) / count, 0.0f, 1.0f);
            const float forward = size * (chance(own + 4) * 1.5f - 0.35f + age * 0.8f);
            const float big = size * (0.6f + 0.8f * chance(own + 5)) * (0.55f + 0.75f * age);
            const float jump = size * (0.5f + 1.3f * chance(own + 6));
            const float p[3] = { fall.landing[0][0] + (fall.landing[1][0] - fall.landing[0][0]) * t + fall.out[0] * forward,
                                 fall.foot + jump * 4.0f * age * (1.0f - age) * 0.8f,
                                 fall.landing[0][1] + (fall.landing[1][1] - fall.landing[0][1]) * t +
                                     fall.out[1] * forward };
            float rx = water.eye[2] - p[2], rz = p[0] - water.eye[0];
            const float length = std::max(hypotf(rx, rz), 0.01f);
            rx *= big / length;
            rz *= big / length;
            const auto corner = [&](float x, float y) {
                return WaterFrame::Corner{ { p[0] + rx * x, p[1] + big * y, p[2] + rz * x }, { x + i * 8.0f, y, age } };
            };
            const WaterFrame::Corner q[4] = { corner(-1, -1), corner(1, -1), corner(1, 1), corner(-1, 1) };
            for (const int k : { 0, 1, 2, 0, 2, 3 }) {
                splashes.push_back(q[k]);
            }
        }
        glUniform1f(at("uKind"), 2.0f);
        glUniform1f(at("uBulge"), 0.0f);
        draw(splashes);
    }
    if (!surfaces.empty()) {
        glDepthMask(GL_TRUE);
        glDisable(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, sFx.depthFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fb.fbo);
        glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    }
}

namespace {

// Drawn on the far side of a box around the mist, so it also works from within.
const char* kMistFs = POSTFX_GLSL_VERSION R"GLSL(
in vec3 vPos;
in float vFog;
uniform vec3 uEye;
uniform vec2 uDepth;
uniform vec2 uScreen;
uniform sampler2D uBehind;
uniform vec3 uLeast, uMost;
uniform float uRound;
uniform float uThick;
uniform float uUnder; // how far under water the eye is; negative: above it
uniform vec3 uColor;
uniform vec2 uWind;
uniform float uTime;
out vec4 oColor;

float chance(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
float hills(vec2 p) {
    vec2 i = floor(p), f = p - i;
    vec2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    return mix(mix(chance(i), chance(i + vec2(1.0, 0.0)), u.x),
               mix(chance(i + vec2(0.0, 1.0)), chance(i + vec2(1.0, 1.0)), u.x), u.y);
}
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

void main() {
    // It lies on the water, and its straight edge would show from below.
    float dry = 1.0 - smoothstep(-4.0, 3.0, uUnder);
    if (dry <= 0.0 || (uRound < 0.5 && uEye.y < uLeast.y)) {
        discard;
    }
    vec3 ray = vPos - uEye; // 1: the side of the box this was drawn on
    vec3 safe = mix(ray, vec3(1e-4), lessThan(abs(ray), vec3(1e-4)));
    vec3 a = (uLeast - uEye) / safe, b = (uMost - uEye) / safe;
    vec3 near = min(a, b), far = max(a, b);
    float from = max(max(near.x, max(near.y, near.z)), 0.0), to = min(far.x, min(far.y, far.z));
    if (to <= from || 1.0 < (from + to) * 0.5) {
        discard;
    }
    float d = texture(uBehind, gl_FragCoord.xy / uScreen).r;
    float bottom = d > 0.99999 ? 1e6 : uDepth.y / min(d * 2.0 - 1.0 - uDepth.x, -1e-9);
    to = min(to, bottom * gl_FragCoord.w);
    if (to <= from) {
        discard;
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

GLuint sMistProgram = 0;
bool sMistTried = false;

} // namespace

void GfxRenderingAPIOGL::DrawMist(int fbId, const std::vector<MistBank>& banks, const WaterField& field,
                                  const WaterFrame& frame) {
    const FramebufferOGL& fb = mFrameBuffers[fbId];
    if (fb.fbo == 0 || !fb.has_depth_buffer || fb.msaa_level > 1 || !Ready()) {
        return;
    }
    GLint view[4];
    glGetIntegerv(GL_VIEWPORT, view);
    const SavedState saved;
    if ((!sWater.tried && !InitWater()) || sWater.vao == 0) {
        return;
    }
    if (!sMistTried) {
        sMistTried = true;
        sMistProgram = LinkWater(kWaterVs, kMistFs);
    }
    if (sMistProgram == 0) {
        return;
    }
    CopyDepth(fb.fbo, (int)fb.width, (int)fb.height);
    glBindFramebuffer(GL_FRAMEBUFFER, fb.fbo);
    glViewport(view[0], view[1], view[2], view[3]);
    glEnable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, sFx.depth);
    glBindVertexArray(sWater.vao);
    glBindBuffer(GL_ARRAY_BUFFER, sWater.vbo);
    glUseProgram(sMistProgram);
    const auto at = [](const char* name) { return glGetUniformLocation(sMistProgram, name); };
    glUniform1i(at("uBehind"), 0);
    glUniformMatrix4fv(at("uMatrix"), 1, GL_FALSE, &frame.matrix[0][0]);
    glUniform4fv(at("uDepthRow"), 1, frame.depthRow);
    glUniform3fv(at("uEye"), 1, frame.eye);
    glUniform2f(at("uFog"), frame.fogMul, frame.fogOffset);
    glUniform2fv(at("uDepth"), 1, frame.depth);
    glUniform2f(at("uScreen"), (float)fb.width, (float)fb.height);
    glUniform2fv(at("uWind"), 1, field.wind);
    glUniform1f(at("uTime"), frame.time);
    glUniform1f(at("uUnder"), frame.under);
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
        static const uint8_t kBox[36] = { 0, 1, 3, 0, 3, 2, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4,
                                          2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 3, 7, 1, 7, 5 };
        WaterFrame::Corner box[36];
        for (int i = 0; i < 36; i++) {
            for (int c = 0; c < 3; c++) {
                box[i].pos[c] = (kBox[i] >> c) & 1 ? most[c] : least[c];
            }
        }
        glBufferData(GL_ARRAY_BUFFER, sizeof(box), box, GL_STREAM_DRAW);
        glUniform3fv(at("uLeast"), 1, least);
        glUniform3fv(at("uMost"), 1, most);
        glUniform1f(at("uRound"), bank.round ? 1.0f : 0.0f);
        glUniform1f(at("uThick"), bank.thick);
        glUniform3fv(at("uColor"), 1, bank.color);
        glDrawArrays(GL_TRIANGLES, 0, 36);
    }
}

// Dual Kawase blur: the picture is halved a few times, then doubled back up, with a few
// spread-out samples at every step. Wide and soft for very little work.
namespace {

struct BlurLook {
    int steps;    // how many times the picture is halved; each one doubles the blur
    float spread; // how far apart the samples sit, in pixels of each step
};
constexpr BlurLook kMenuBlur = { 4, 1.5f }; // the game behind the settings menu
constexpr int kMostBlurSteps = 6;

// A strength where each whole step doubles the blur: whole steps halve the picture, and the
// spread covers what is in between, so the strength changes the blur smoothly.
BlurLook LookForStrength(float strength) {
    strength = std::fmin(std::fmax(strength, 1.0f), (float)kMostBlurSteps);
    const int steps = (int)std::lround(strength);
    return { steps, std::exp2(strength - (float)steps) };
}

const char* kBlurDownFs = POSTFX_GLSL_VERSION R"GLSL(
in vec2 vUv;
out vec4 oColor;
uniform sampler2D uTex;
uniform vec2 uOffset; // half a pixel of the picture read, times the spread
void main() {
    vec4 c = texture(uTex, vUv) * 4.0;
    c += texture(uTex, vUv - uOffset);
    c += texture(uTex, vUv + uOffset);
    c += texture(uTex, vUv + vec2(uOffset.x, -uOffset.y));
    c += texture(uTex, vUv - vec2(uOffset.x, -uOffset.y));
    oColor = vec4(c.rgb / 8.0, 1.0);
}
)GLSL";

const char* kBlurUpFs = POSTFX_GLSL_VERSION R"GLSL(
in vec2 vUv;
out vec4 oColor;
uniform sampler2D uTex;
uniform vec2 uOffset;
void main() {
    vec2 o = uOffset;
    vec4 c = texture(uTex, vUv + vec2(-2.0 * o.x, 0.0));
    c += texture(uTex, vUv + vec2(2.0 * o.x, 0.0));
    c += texture(uTex, vUv + vec2(0.0, -2.0 * o.y));
    c += texture(uTex, vUv + vec2(0.0, 2.0 * o.y));
    c += texture(uTex, vUv + vec2(-o.x, o.y)) * 2.0;
    c += texture(uTex, vUv + o) * 2.0;
    c += texture(uTex, vUv + vec2(o.x, -o.y)) * 2.0;
    c += texture(uTex, vUv - o) * 2.0;
    oColor = vec4(c.rgb / 12.0, 1.0);
}
)GLSL";

struct BlurPrograms {
    bool tried = false;
    GLuint down = 0, up = 0, vao = 0, fbo = 0;
};
BlurPrograms sBlurPrograms;

// The smaller pictures one blur works through, each half the size of the one before.
struct BlurSteps {
    GLuint textures[kMostBlurSteps] = {};
    int width = 0, height = 0; // of the picture they were made for
};
BlurSteps sPauseBlurSteps, sMenuBlurSteps;

GLuint LinkBlur(const char* fragment) {
    const GLuint vs = Compile(GL_VERTEX_SHADER, kPostFxVs), fs = Compile(GL_FRAGMENT_SHADER, fragment);
    if (vs == 0 || fs == 0) {
        return 0;
    }
    const GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

bool BlurReady() {
    BlurPrograms& p = sBlurPrograms;
    if (!p.tried) {
        p.tried = true;
        p.down = LinkBlur(kBlurDownFs);
        p.up = LinkBlur(kBlurUpFs);
        glGenVertexArrays(1, &p.vao);
        glGenFramebuffers(1, &p.fbo);
        if (p.down == 0 || p.up == 0) {
            fprintf(stderr, "[effects] blur disabled: setup failed\n");
        }
    }
    return p.down != 0 && p.up != 0;
}

int StepSize(int full, int step) {
    const int size = full >> (step + 1);
    return size > 0 ? size : 1;
}

void MakeBlurSteps(BlurSteps& steps, int width, int height) {
    if (steps.width == width && steps.height == height) {
        return;
    }
    for (int i = 0; i < kMostBlurSteps; i++) {
        MakeTexture(steps.textures[i], StepSize(width, i), StepSize(height, i));
    }
    steps.width = width;
    steps.height = height;
}

// Draws texture `from` (fromWidth x fromHeight) with `program` into what is bound for drawing.
void BlurStep(GLuint program, float spread, GLuint from, int fromWidth, int fromHeight, int toWidth, int toHeight) {
    glViewport(0, 0, toWidth, toHeight);
    glUseProgram(program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, from);
    glUniform1i(glGetUniformLocation(program, "uTex"), 0);
    glUniform2f(glGetUniformLocation(program, "uOffset"), 0.5f * spread / fromWidth, 0.5f * spread / fromHeight);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

void DrawIntoStep(const BlurSteps& steps, int step) {
    glBindFramebuffer(GL_FRAMEBUFFER, sBlurPrograms.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, steps.textures[step], 0);
}

// Blurs texture `from` (width x height). The result is the first step, at half the size.
// Call with BlurReady() true and the GL state saved.
GLuint Blur(const BlurLook& look, BlurSteps& steps, GLuint from, int width, int height) {
    MakeBlurSteps(steps, width, height);
    glBindVertexArray(sBlurPrograms.vao);
    // Down: the picture, then each step, into the next smaller step.
    int fromWidth = width, fromHeight = height;
    for (int i = 0; i < look.steps; i++) {
        DrawIntoStep(steps, i);
        BlurStep(sBlurPrograms.down, look.spread, from, fromWidth, fromHeight, StepSize(width, i),
                 StepSize(height, i));
        from = steps.textures[i];
        fromWidth = StepSize(width, i);
        fromHeight = StepSize(height, i);
    }
    // Up: each step into the next larger one.
    for (int i = look.steps - 2; i >= 0; i--) {
        DrawIntoStep(steps, i);
        BlurStep(sBlurPrograms.up, look.spread, steps.textures[i + 1], StepSize(width, i + 1),
                 StepSize(height, i + 1), StepSize(width, i), StepSize(height, i));
    }
    return steps.textures[0];
}

// The game behind the settings menu, blurred.
GLuint MenuBackdrop(GLuint shown, int width, int height) {
    return Blur(kMenuBlur, sMenuBlurSteps, shown, width, height);
}

} // namespace

void GfxRenderingAPIOGL::BlurFramebuffer(int fbId, float strength) {
    if (fbId < 0 || fbId >= (int)mFrameBuffers.size()) {
        return;
    }
    const FramebufferOGL& fb = mFrameBuffers[fbId];
    const int w = (int)fb.width, h = (int)fb.height;
    if (fb.clrbuf == 0 || fb.fbo == 0 || fb.msaa_level > 1 || w < 16 || h < 16) {
        return;
    }
    const SavedState saved;
    if (!BlurReady()) {
        return;
    }
    const BlurLook look = LookForStrength(strength);
    const GLuint blurred = Blur(look, sPauseBlurSteps, fb.clrbuf, w, h);
    // Doubled back up into the picture itself.
    glBindFramebuffer(GL_FRAMEBUFFER, fb.fbo);
    BlurStep(sBlurPrograms.up, look.spread, blurred, StepSize(w, 0), StepSize(h, 0), w, h);
}

} // namespace Fast

#endif
