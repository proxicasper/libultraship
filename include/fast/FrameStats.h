#pragma once

#include <chrono>
#include <cstdint>

namespace Fast {

// What drawing has cost, counted up for whoever reads (and resets) it: the Artist Hub's log.
struct FrameStats {
    uint32_t pictures = 0;      // drawn frames, in-between ones included
    uint32_t triangles = 0;
    uint32_t drawCalls = 0;
    uint32_t shadersMade = 0;   // compiled while playing: a common cause of hitches
    uint32_t shadersAhead = 0;  // part of shadersMade: built before anything needed them (ShaderMemory.h)
    uint32_t texturesSent = 0;
    uint32_t late = 0;          // pictures that missed a refresh of the screen
    double longest = 0.0;       // the longest time between two pictures, and how much of it was drawing
    double longestDraw = 0.0;
    double drawMs = 0.0;        // working through the game's drawing commands, this computer's processor
    double shaderMs = 0.0;      // part of drawMs
    double effectsMs = 0.0;
    double menuMs = 0.0;
    double waitMs = 0.0;        // showing the picture: waiting for the graphics card or the screen's refresh
};

FrameStats& GetFrameStats();

// Adds the time until it goes out of scope.
class FrameTimer {
  public:
    explicit FrameTimer(double& to) : mTo(to), mStart(std::chrono::steady_clock::now()) {
    }
    ~FrameTimer() {
        mTo += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - mStart).count();
    }

  private:
    double& mTo;
    std::chrono::steady_clock::time_point mStart;
};

} // namespace Fast
