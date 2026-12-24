#pragma once

#include <cstddef>
#include <cstdint>

#include "fast/backends/shared_shader.h"

// What the Artist Hub's grass, water, waterfalls and mist (scene_*.cpp) need from a graphics system to draw into the
// middle of the game's picture. Each backend has one painter (gfx_*_painter.cpp); nothing else in them knows about
// those things, so they look the same everywhere.

namespace Fast {

// Programs, buffers and pictures are numbers from the painter. 0: none.
using PaintId = int;

enum class PaintBlend {
    None,
    Over,        // by its alpha; the alpha that's there stays
    CoverTinted, // the colour already times its alpha; the alpha that's there stays
    Average,     // by its alpha, and the alpha adds up
};

// Marks spots of the picture, or draws only where they are marked.
struct PaintStencil {
    enum class When { Always, Equal };
    enum class Then { Keep, Replace, Increase, Invert }; // where it is drawn
    When when = When::Always;
    Then then = Then::Keep;
    uint8_t mark = 0;    // what is compared and put there
    uint8_t reads = 0;   // which bits are compared; both this and `writes` 0: not used at all
    uint8_t writes = 0;  // which bits can change
    bool Used() const {
        return reads != 0 || writes != 0;
    }
    bool operator==(const PaintStencil&) const = default;
};

struct PaintLook {
    PaintBlend blend = PaintBlend::None;
    bool color = true;       // draws the colour
    bool alpha = false;      // draws the alpha too
    bool depthTest = true;   // only in front of what's there
    bool depthWrite = false;
    PaintStencil stencil;
    bool operator==(const PaintLook&) const = default;
};

struct PaintPicture {
    enum class Kind {
        Bytes,     // RGBA, a byte each
        Halves,    // RGBA, half floats
        Floats,    // RGBA, floats
        LikeFrame, // as large as the game's picture and stored the same way, to copy it into
    };
    Kind kind = Kind::Bytes;
    int width = 1, height = 1;
    bool smooth = true; // blends neighbouring pixels
    bool repeat = false;
    bool levels = false; // has smaller versions of itself for further away
    bool target = false; // can be drawn into
};

class ScenePainter {
  public:
    virtual ~ScenePainter() = default;

    // Starts drawing into framebuffer fbId, which the game is drawing to, in the viewport and scissor in use. Finish
    // puts back all the game had set. False when that isn't possible right now.
    virtual bool Start(int fbId) = 0;
    virtual void Finish() = 0;
    // Whether CopyFrame and CopyDepth work there: not with MSAA.
    virtual bool CanCopy(int fbId) = 0;
    // Of the framebuffer, and x, y, width and height of the viewport in it.
    virtual int Width() = 0;
    virtual int Height() = 0;
    virtual const float* Viewport() = 0;
    // Whether the game's matrices for this graphics system have y = -1 at the last row (see SetMatrix).
    virtual bool TurnsMatrices() = 0;

    virtual PaintId MakeProgram(const SharedShader& shader) = 0; // 0 when it fails, with a message
    // `data` can be null for a picture that is drawn or copied into.
    virtual PaintId MakePicture(const PaintPicture& look, const void* data) = 0;
    virtual void ChangePicture(PaintId picture, const void* data) = 0; // all of it
    virtual void MakeLevels(PaintId picture) = 0;
    virtual void FreePicture(PaintId picture) = 0;
    // Buffers of corners, or of which corners make up triangles (uint32_t).
    // often: filled anew for nearly every draw.
    virtual PaintId MakeBuffer(bool often) = 0;
    virtual void FillBuffer(PaintId buffer, const void* data, size_t size) = 0;
    virtual void FreeBuffer(PaintId buffer) = 0;

    // The framebuffer's picture into a LikeFrame one, and its depth into kDepthCopy or back.
    virtual void CopyFrame(PaintId to) = 0;
    virtual void CopyDepth() = 0;
    virtual void RestoreDepth() = 0;
    static constexpr PaintId kDepthCopy = -1;

    // Draws into a picture instead, empty at first if `clear` is set; 0: into the framebuffer again.
    virtual void DrawInto(PaintId picture, bool clear) = 0;

    // What the next Draw uses. All of it stays set until changed or Finish.
    virtual void SetProgram(PaintId program) = 0;
    virtual void SetLook(const PaintLook& look) = 0;
    virtual void SetValues(const void* values, size_t size) = 0;
    virtual void SetPicture(int slot, PaintId picture) = 0;
    virtual void SetCorners(int slot, PaintId buffer) = 0;
    virtual void Draw(uint32_t first, uint32_t count) = 0;
    // The triangles in `order`, once for each of the first copies in corner buffer 1.
    virtual void DrawCopies(PaintId order, uint32_t first, uint32_t count, uint32_t copies) = 0;
};

// A frame's matrix as the painter's shaders take it.
inline void SetMatrix(float (&to)[4][4], const float (&matrix)[4][4], ScenePainter& painter) {
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            to[r][c] = c == 1 && painter.TurnsMatrices() ? -matrix[r][c] : matrix[r][c];
        }
    }
}

} // namespace Fast
