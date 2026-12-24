#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "fast/Grass.h"
#include "fast/Water.h"
#include "fast/backends/scene_painter.h"

// The Artist Hub's grass, water, waterfalls and mist, drawn into the middle of the game's picture. Written once for
// every graphics system: what they need from it is in scene_painter.h.

namespace Fast {

// A program made when it is first needed. 0 for good when that failed.
class PaintProgram {
  public:
    PaintId Get(ScenePainter& painter, const SharedShader& shader) {
        if (!mTried) {
            mTried = true;
            mId = painter.MakeProgram(shader);
        }
        return mId;
    }
    bool Failed() const {
        return mTried && mId == 0;
    }

  private:
    bool mTried = false;
    PaintId mId = 0;
};

class GrassArt {
  public:
    explicit GrassArt(ScenePainter& painter) : mPainter(painter) {
    }
    // The plants in frame.ranges.
    void Draw(int fbId, const GrassField& field, const GrassFrame& frame);
    // Over the ground they grow on: their colour where plants are left out, and their shade.
    void DrawGround(int fbId, const GrassField& field, const GrassFrame& frame);

  private:
    struct Cell {
        uint32_t stamp = 0;
        PaintId copies = 0;
    };
    struct Part {
        uint32_t first = 0, count = 0;
    };
    void TakeField(const GrassField& field);
    void TakeGround(const GrassField& field);
    void ForgetCells(const GrassField& field, bool all);
    PaintId CopiesOf(uint32_t index, const GrassCell& cell);

    ScenePainter& mPainter;
    PaintProgram mPlantProgram, mGroundProgram;
    uint32_t mGeneration = 0, mGroundGeneration = 0; // GrassField::generation of what's here
    PaintId mVertices = 0, mOrder = 0, mSpots = 0;
    std::vector<PaintId> mPictures;
    std::unordered_map<uint32_t, Cell> mCells; // the plants of each cell that has been in view
    PaintId mGround = 0;
    std::vector<Part> mParts; // each plant's ground
};

struct WaterValues; // what its shader gets

class WaterArt {
  public:
    explicit WaterArt(ScenePainter& painter) : mPainter(painter) {
    }
    // Keeps a copy of the picture before its water is drawn, with its depth the first time in a picture. False when
    // that isn't possible, e.g. with MSAA.
    bool Prepare(int fbId, bool first);
    // Draws over the water there.
    void Draw(int fbId, const WaterField& field, const WaterFrame& frame);

  private:
    bool Ready();
    void FindTypical(const WaterFrame& frame);
    void TakeRocks(const WaterField::Rocks& rocks);
    void FillCorners(const std::vector<WaterFrame::Corner>& corners);
    void ClearMarks(uint8_t which);
    void DrawWithin(const WaterFrame& frame, WaterValues& values);
    void DrawShape(const WaterField& field, const WaterFrame& frame, WaterValues& values);
    void DrawGames(const WaterFrame& frame);

    ScenePainter& mPainter;
    PaintProgram mProgram, mTypicalProgram, mSmoothProgram, mClearProgram;
    PaintId mCorners = 0;
    PaintId mWhole = 0;            // a triangle that covers everything
    PaintId mBefore = 0;           // the picture just before the Artist Hub's water
    PaintId mClear = 0;            // the picture without water, before the first water of a picture
    PaintId mNow = 0;              // the picture just before water laid later in the same picture
    PaintId mFew = 0, mTypical = 0; // the water in 64 x 64 points, and its average colour over the last moments
    unsigned int mTypicalFrame = 0;
    PaintId mRocks = 0; // where the rocks in the water are (WaterField::Rocks)
    int mRocksVersion = -1;
};

// In place of the game's.
class WaterfallArt {
  public:
    explicit WaterfallArt(ScenePainter& painter) : mPainter(painter) {
    }
    bool Works(int fbId) const {
        return mPainter.CanCopy(fbId) && !mProgram.Failed();
    }
    // water: the surfaces in view, which hide what's below them.
    void Draw(int fbId, const std::vector<Waterfall>& falls, const WaterField& field, const WaterFrame& water);

  private:
    ScenePainter& mPainter;
    PaintProgram mProgram;
    PaintId mCorners = 0;
};

// Over everything drawn so far.
class MistArt {
  public:
    explicit MistArt(ScenePainter& painter) : mPainter(painter) {
    }
    void Draw(int fbId, const std::vector<MistBank>& banks, const WaterField& field, const WaterFrame& frame);

  private:
    ScenePainter& mPainter;
    PaintProgram mProgram;
    PaintId mCorners = 0;
};

struct SceneArt {
    explicit SceneArt(ScenePainter& painter) : grass(painter), water(painter), waterfalls(painter), mist(painter) {
    }
    GrassArt grass;
    WaterArt water;
    WaterfallArt waterfalls;
    MistArt mist;
};

} // namespace Fast
