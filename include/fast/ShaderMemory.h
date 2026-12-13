#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>

namespace Fast {

// Building a shader can take longer than a whole picture, so the game would hitch each time a place or an effect needs
// one for the first time. The shaders a game has needed are kept in a small text file next to its settings, and
// the next start builds them during the opening logo instead. Shaders that belong to a mod are left out: their numbers
// mean something else the next time.
namespace ShaderMemory {

// Writes down a shader the game just needed.
void Remember(uint64_t id0, uint64_t id1);

// The next shader to build ahead of time, or false when there are none left.
bool Next(std::pair<uint64_t, uint64_t>& ids);

// How many are left to build ahead of time, and how many there were, for a loading bar.
size_t Left();
size_t Total();

} // namespace ShaderMemory
} // namespace Fast
