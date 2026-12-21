#pragma once

namespace Ship {

// Artist Hub: keeps the windows over the game inside it, whole, for as long as the mouse is inside it too. Dragged to
// a side or corner they snap to that half or quarter (the top: the whole game), and dragged away again they get their
// old size back. When the game's own window changes size, they keep their share of it.
namespace WindowSnap {

/// Right after ImGui::NewFrame.
void Update(bool fullscreen);
/// Right before ImGui::Begin of a window that can be moved: it stays part of the game's window, rather than becoming
/// one of the desktop's as soon as a corner sticks out.
void KeepInGame(const char* name);

} // namespace WindowSnap
} // namespace Ship
