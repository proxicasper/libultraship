// Draws the Artist Hub's grass, water, waterfalls and mist (scene_art.h) with OpenGL.
#include "ship/window/Window.h"
#if defined(ENABLE_OPENGL) && !defined(USE_OPENGLES)

#include <optional>
#include <vector>

#include "fast/backends/gfx_opengl.h"
#include "fast/backends/gfx_opengl_effects.h"
#include "fast/backends/scene_painter.h"

namespace Fast {
namespace {

struct PainterProgram {
    GLuint program = 0;
    GLint values = -1;
    CornerLayout corners;
};

struct PainterPicture {
    PaintPicture look;
    GLuint texture = 0;
};

struct PainterBuffer {
    GLuint buffer = 0;
    bool often = false;
};

// Puts something new into the first free place of a list. Its number: that place + 1.
template <typename T> PaintId Keep(std::vector<T>& list, const T& thing, GLuint T::*handle) {
    for (size_t i = 0; i < list.size(); i++) {
        if (list[i].*handle == 0) {
            list[i] = thing;
            return (PaintId)i + 1;
        }
    }
    list.push_back(thing);
    return (PaintId)list.size();
}

struct CornerFormat {
    GLint parts;
    GLenum type;
    GLboolean normalized;
};

CornerFormat FormatOf(CornerPart part) {
    switch (part) {
        case CornerPart::Float1:
            return { 1, GL_FLOAT, GL_FALSE };
        case CornerPart::Float2:
            return { 2, GL_FLOAT, GL_FALSE };
        case CornerPart::Float3:
            return { 3, GL_FLOAT, GL_FALSE };
        case CornerPart::Color:
            return { 4, GL_UNSIGNED_BYTE, GL_TRUE };
        case CornerPart::Signed:
            return { 4, GL_BYTE, GL_TRUE };
    }
    return {};
}

struct PixelFormat {
    GLint stored;
    GLenum type;
};

PixelFormat FormatOf(PaintPicture::Kind kind) {
    switch (kind) {
        case PaintPicture::Kind::Halves:
            return { GL_RGBA16F, GL_FLOAT };
        case PaintPicture::Kind::Floats:
            return { GL_RGBA32F, GL_FLOAT };
        default:
            return { GL_RGBA8, GL_UNSIGNED_BYTE };
    }
}

void SetSwitch(GLenum what, bool on) {
    if (on) {
        glEnable(what);
    } else {
        glDisable(what);
    }
}

} // namespace

class ScenePainterOGL final : public ScenePainter {
  public:
    explicit ScenePainterOGL(const std::vector<FramebufferOGL>& framebuffers) : mFramebuffers(framebuffers) {
    }

    bool Start(int fbId) override {
        mFrame = &mFramebuffers[fbId];
        GLint viewport[4];
        glGetIntegerv(GL_VIEWPORT, viewport);
        for (int i = 0; i < 4; i++) {
            mViewport[i] = (float)viewport[i];
        }
        mSaved.emplace();
        if (mVao == 0) {
            glGenVertexArrays(1, &mVao);
            glGenFramebuffers(1, &mFbo);
        }
        glBindVertexArray(mVao);
        glActiveTexture(GL_TEXTURE0 + kSpareUnit);
        mProgram = nullptr;
        mChanged[0] = mChanged[1] = true;
        DrawInto(0, false);
        return true;
    }

    void Finish() override {
        mSaved.reset();
    }

    bool CanCopy(int fbId) override {
        const FramebufferOGL& fb = mFramebuffers[fbId];
        return fb.fbo != 0 && fb.has_depth_buffer && fb.msaa_level <= 1;
    }

    int Width() override {
        return (int)mFrame->width;
    }
    int Height() override {
        return (int)mFrame->height;
    }
    const float* Viewport() override {
        return mViewport;
    }
    bool TurnsMatrices() override {
        return false;
    }

    PaintId MakeProgram(const SharedShader& shader) override {
        const bool copies = shader.corners.size[1] != 0;
        if (copies && (glVertexAttribDivisor == nullptr || glDrawElementsInstanced == nullptr)) {
            fprintf(stderr, "[effects] %s disabled: needs OpenGL 3.3\n", shader.name);
            return 0;
        }
        PainterProgram made;
        made.program = Link(shader);
        if (made.program == 0) {
            fprintf(stderr, "[effects] %s disabled: setup failed\n", shader.name);
            return 0;
        }
        made.corners = shader.corners;
        made.values = glGetUniformLocation(made.program, "uValues");
        glUseProgram(made.program);
        for (size_t i = 0; i < shader.pictures.size(); i++) {
            glUniform1i(glGetUniformLocation(made.program, shader.pictures[i].name), (GLint)i);
        }
        mProgram = nullptr;
        mPrograms.push_back(made);
        return (PaintId)mPrograms.size();
    }

    PaintId MakePicture(const PaintPicture& look, const void* data) override {
        PainterPicture picture;
        picture.look = look;
        glGenTextures(1, &picture.texture);
        glBindTexture(GL_TEXTURE_2D, picture.texture);
        const GLint mag = look.smooth ? GL_LINEAR : GL_NEAREST;
        const GLint levels = look.smooth ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST;
        const GLint wrap = look.repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, look.levels ? levels : mag);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
        Fill(picture.look, data);
        if (look.levels && data != nullptr) {
            glGenerateMipmap(GL_TEXTURE_2D);
        }
        return Keep(mPictures, picture, &PainterPicture::texture);
    }

    void ChangePicture(PaintId id, const void* data) override {
        const PainterPicture& picture = mPictures[id - 1];
        glBindTexture(GL_TEXTURE_2D, picture.texture);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, picture.look.width, picture.look.height, GL_RGBA,
                        FormatOf(picture.look.kind).type, data);
    }

    void MakeLevels(PaintId id) override {
        glBindTexture(GL_TEXTURE_2D, mPictures[id - 1].texture);
        glGenerateMipmap(GL_TEXTURE_2D);
    }

    void FreePicture(PaintId id) override {
        if (id > 0) {
            glDeleteTextures(1, &mPictures[id - 1].texture);
            mPictures[id - 1] = {};
        }
    }

    PaintId MakeBuffer(bool often) override {
        PainterBuffer buffer;
        buffer.often = often;
        glGenBuffers(1, &buffer.buffer);
        return Keep(mBuffers, buffer, &PainterBuffer::buffer);
    }

    void FillBuffer(PaintId id, const void* data, size_t size) override {
        const PainterBuffer& buffer = mBuffers[id - 1];
        glBindBuffer(GL_ARRAY_BUFFER, buffer.buffer);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)size, data, buffer.often ? GL_STREAM_DRAW : GL_STATIC_DRAW);
    }

    void FreeBuffer(PaintId id) override {
        if (id > 0) {
            glDeleteBuffers(1, &mBuffers[id - 1].buffer);
            mBuffers[id - 1] = {};
        }
    }

    void CopyFrame(PaintId to) override {
        PainterPicture& picture = mPictures[to - 1];
        if (picture.look.width != Width() || picture.look.height != Height()) {
            picture.look.width = Width();
            picture.look.height = Height();
            glBindTexture(GL_TEXTURE_2D, picture.texture);
            Fill(picture.look, nullptr);
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, mFrame->fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, mFbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, picture.texture, 0);
        CopyAll(GL_COLOR_BUFFER_BIT);
        DrawInto(0, false);
    }

    void CopyDepth() override {
        if (mDepthWidth != Width() || mDepthHeight != Height()) {
            MakeDepth();
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, mFrame->fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, mDepthFbo);
        CopyAll(GL_DEPTH_BUFFER_BIT);
        DrawInto(0, false);
    }

    void RestoreDepth() override {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, mDepthFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, mFrame->fbo);
        glDepthMask(GL_TRUE);
        CopyAll(GL_DEPTH_BUFFER_BIT);
        DrawInto(0, false);
    }

    void DrawInto(PaintId id, bool clear) override {
        SetSwitch(GL_SCISSOR_TEST, id == 0);
        if (id == 0) {
            glBindFramebuffer(GL_FRAMEBUFFER, mFrame->fbo);
            glViewport((GLint)mViewport[0], (GLint)mViewport[1], (GLsizei)mViewport[2], (GLsizei)mViewport[3]);
            return;
        }
        const PainterPicture& picture = mPictures[id - 1];
        glBindFramebuffer(GL_FRAMEBUFFER, mFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, picture.texture, 0);
        glViewport(0, 0, picture.look.width, picture.look.height);
        if (clear) {
            const GLfloat none[4] = {};
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            glClearBufferfv(GL_COLOR, 0, none);
        }
    }

    void SetProgram(PaintId id) override {
        mProgram = &mPrograms[id - 1];
        glUseProgram(mProgram->program);
        mChanged[0] = mChanged[1] = true;
    }

    void SetLook(const PaintLook& look) override {
        SetSwitch(GL_BLEND, look.blend != PaintBlend::None);
        switch (look.blend) {
            case PaintBlend::None:
                break;
            case PaintBlend::Over:
                glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
                break;
            case PaintBlend::CoverTinted:
                glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
                break;
            case PaintBlend::Average:
                glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                break;
        }
        const GLboolean color = look.color ? GL_TRUE : GL_FALSE;
        glColorMask(color, color, color, look.color && look.alpha ? GL_TRUE : GL_FALSE);
        SetSwitch(GL_DEPTH_TEST, look.depthTest);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(look.depthWrite ? GL_TRUE : GL_FALSE);
        SetStencil(look.stencil);
    }

    void SetValues(const void* values, size_t size) override {
        glUniform4fv(mProgram->values, (GLsizei)(size / (4 * sizeof(float))), (const GLfloat*)values);
    }

    void SetPicture(int slot, PaintId picture) override {
        glActiveTexture(GL_TEXTURE0 + slot);
        glBindTexture(GL_TEXTURE_2D, picture == kDepthCopy ? mDepth : picture == 0 ? 0 : mPictures[picture - 1].texture);
        glActiveTexture(GL_TEXTURE0 + kSpareUnit); // where pictures are made and changed
    }

    void SetCorners(int slot, PaintId buffer) override {
        mCorners[slot] = mBuffers[buffer - 1].buffer;
        mChanged[slot] = true;
    }

    void Draw(uint32_t first, uint32_t count) override {
        UseCorners();
        glDrawArrays(GL_TRIANGLES, (GLint)first, (GLsizei)count);
    }

    void DrawCopies(PaintId order, uint32_t first, uint32_t count, uint32_t copies) override {
        UseCorners();
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mBuffers[order - 1].buffer);
        glDrawElementsInstanced(GL_TRIANGLES, (GLsizei)count, GL_UNSIGNED_INT, (const void*)(first * sizeof(uint32_t)),
                                (GLsizei)copies);
    }

  private:
    static constexpr int kSpareUnit = kEffectTextures - 1;
    static_assert(kMostShaderPictures <= kSpareUnit);

    static GLuint Link(const SharedShader& shader) {
        const GLuint vertex = CompileGl(GL_VERTEX_SHADER, GlslVertexText(shader, POSTFX_GLSL_VERSION));
        const GLuint fragment = CompileGl(GL_FRAGMENT_SHADER, GlslFragmentText(shader, POSTFX_GLSL_VERSION));
        GLuint program = 0;
        if (vertex != 0 && fragment != 0) {
            program = glCreateProgram();
            glAttachShader(program, vertex);
            glAttachShader(program, fragment);
            for (size_t i = 0; i < shader.corners.parts.size(); i++) {
                glBindAttribLocation(program, (GLuint)i, shader.corners.parts[i].name);
            }
            glLinkProgram(program);
            GLint ok = 0;
            glGetProgramiv(program, GL_LINK_STATUS, &ok);
            if (!ok) {
                glDeleteProgram(program);
                program = 0;
            }
        }
        glDeleteShader(vertex);
        glDeleteShader(fragment);
        return program;
    }

    // Gives the picture in use its size and content.
    static void Fill(const PaintPicture& look, const void* data) {
        const PixelFormat format = FormatOf(look.kind);
        glTexImage2D(GL_TEXTURE_2D, 0, format.stored, look.width, look.height, 0, GL_RGBA, format.type, data);
    }

    void MakeDepth() {
        if (mDepth == 0) {
            glGenTextures(1, &mDepth);
            glGenFramebuffers(1, &mDepthFbo);
        }
        mDepthWidth = Width();
        mDepthHeight = Height();
        glBindTexture(GL_TEXTURE_2D, mDepth);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, mDepthWidth, mDepthHeight, 0, GL_DEPTH_STENCIL,
                     GL_UNSIGNED_INT_24_8, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindFramebuffer(GL_FRAMEBUFFER, mDepthFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, mDepth, 0);
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);
    }

    void CopyAll(GLbitfield what) {
        glDisable(GL_SCISSOR_TEST);
        glBlitFramebuffer(0, 0, Width(), Height(), 0, 0, Width(), Height(), what, GL_NEAREST);
    }

    static void SetStencil(const PaintStencil& stencil) {
        SetSwitch(GL_STENCIL_TEST, stencil.Used());
        if (!stencil.Used()) {
            return;
        }
        GLenum then = GL_KEEP;
        switch (stencil.then) {
            case PaintStencil::Then::Keep:
                break;
            case PaintStencil::Then::Replace:
                then = GL_REPLACE;
                break;
            case PaintStencil::Then::Increase:
                then = GL_INCR;
                break;
            case PaintStencil::Then::Invert:
                then = GL_INVERT;
                break;
        }
        glStencilFunc(stencil.when == PaintStencil::When::Equal ? GL_EQUAL : GL_ALWAYS, stencil.mark, stencil.reads);
        glStencilOp(GL_KEEP, GL_KEEP, then);
        glStencilMask(stencil.writes);
    }

    // Points the program's corners at the buffers, where either is new.
    void UseCorners() {
        for (int slot = 0; slot < 2; slot++) {
            const size_t size = mProgram->corners.size[slot];
            if (!mChanged[slot] || size == 0) {
                continue;
            }
            mChanged[slot] = false;
            glBindBuffer(GL_ARRAY_BUFFER, mCorners[slot]);
            for (size_t i = 0; i < mProgram->corners.parts.size(); i++) {
                const ShaderCorner& part = mProgram->corners.parts[i];
                if (part.buffer != slot) {
                    continue;
                }
                const CornerFormat format = FormatOf(part.part);
                glEnableVertexAttribArray((GLuint)i);
                glVertexAttribPointer((GLuint)i, format.parts, format.type, format.normalized, (GLsizei)size,
                                      (const void*)part.offset);
                if (glVertexAttribDivisor != nullptr) {
                    glVertexAttribDivisor((GLuint)i, (GLuint)slot);
                }
            }
        }
        // The rest stay off: they could point at a buffer that is gone.
        for (size_t i = mProgram->corners.parts.size(); i < mEnabled; i++) {
            glDisableVertexAttribArray((GLuint)i);
        }
        mEnabled = mProgram->corners.parts.size();
    }

    const std::vector<FramebufferOGL>& mFramebuffers;
    const FramebufferOGL* mFrame = nullptr;
    std::optional<SavedGlState> mSaved;
    float mViewport[4] = {};

    std::vector<PainterProgram> mPrograms;
    std::vector<PainterPicture> mPictures;
    std::vector<PainterBuffer> mBuffers;

    GLuint mVao = 0, mFbo = 0;
    GLuint mDepth = 0, mDepthFbo = 0; // kDepthCopy
    int mDepthWidth = 0, mDepthHeight = 0;

    const PainterProgram* mProgram = nullptr;
    GLuint mCorners[2] = {};
    bool mChanged[2] = {};
    size_t mEnabled = 0; // of the corners' parts, how many are on
};

ScenePainter* GfxRenderingAPIOGL::GetPainter() {
    if (!mPainter) {
        mPainter = std::make_unique<ScenePainterOGL>(mFrameBuffers);
    }
    return mPainter.get();
}

} // namespace Fast

#endif
