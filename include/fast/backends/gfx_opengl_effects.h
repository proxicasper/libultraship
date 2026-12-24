#pragma once

// What the Artist Hub's effects on OpenGL share (gfx_opengl_postfx.cpp, gfx_opengl_painter.cpp).
#if defined(ENABLE_OPENGL) && !defined(USE_OPENGLES)

#include <cstdio>
#include <string>

#include "fast/backends/gfx_opengl.h"

#ifdef __APPLE__
#define POSTFX_GLSL_VERSION "#version 410 core\n"
#else
#define POSTFX_GLSL_VERSION "#version 130\n"
#endif

namespace Fast {

inline GLuint CompileGl(GLenum type, const std::string& text) {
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

// The textures at the first units.
constexpr int kEffectTextures = 8;

// Keeps the state the game's renderer relies on, and puts it back at the end of the scope. In
// between, everything that would get in the way of a full-screen pass is off.
class SavedGlState {
  public:
    SavedGlState() {
        glGetIntegerv(GL_CURRENT_PROGRAM, &mProgram);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &mVao);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &mDrawFbo);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &mReadFbo);
        glGetIntegerv(GL_VIEWPORT, mViewport);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &mActive);
        for (int i = 0; i < kEffectTextures; i++) {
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
        for (int i = 0; i < kCapCount; i++) {
            mCaps[i] = glIsEnabled(kCaps[i]);
            glDisable(kCaps[i]);
        }
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    }
    ~SavedGlState() {
        for (int i = 0; i < kEffectTextures; i++) {
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, (GLuint)mTextures[i]);
        }
        glActiveTexture((GLenum)mActive);
        glColorMask(mMask[0], mMask[1], mMask[2], mMask[3]);
        glDepthMask(mDepthMask);
        glDepthFunc((GLenum)mDepthFunc);
        glBindBuffer(GL_ARRAY_BUFFER, (GLuint)mArrayBuffer);
        glBlendFuncSeparate((GLenum)mBlend[0], (GLenum)mBlend[1], (GLenum)mBlend[2], (GLenum)mBlend[3]);
        for (int i = 0; i < kCapCount; i++) {
            if (mCaps[i]) {
                glEnable(kCaps[i]);
            } else {
                glDisable(kCaps[i]);
            }
        }
        glViewport(mViewport[0], mViewport[1], mViewport[2], mViewport[3]);
        glBindVertexArray((GLuint)mVao);
        glUseProgram((GLuint)mProgram);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)mDrawFbo);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)mReadFbo);
    }
    SavedGlState(const SavedGlState&) = delete;
    SavedGlState& operator=(const SavedGlState&) = delete;

  private:
    static constexpr int kCapCount = 6;
    static constexpr GLenum kCaps[kCapCount] = { GL_SCISSOR_TEST, GL_DEPTH_TEST,   GL_BLEND,
                                                 GL_CULL_FACE,    GL_STENCIL_TEST, GL_POLYGON_OFFSET_FILL };
    GLint mProgram = 0, mVao = 0, mDrawFbo = 0, mReadFbo = 0, mActive = 0;
    GLint mViewport[4] = {};
    GLint mTextures[kEffectTextures] = {};
    GLboolean mMask[4] = {};
    GLboolean mDepthMask = GL_TRUE;
    GLint mDepthFunc = 0, mArrayBuffer = 0;
    GLint mBlend[4] = {};
    GLboolean mCaps[kCapCount] = {};
};

} // namespace Fast

#endif
