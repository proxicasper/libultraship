#pragma once

struct SDL_Window;

namespace Fast {
// Linux with X11: the desktop goes on drawing a full screen game itself. Else it hands the screen over to the game, and
// takes it back whenever a notification shows, which blinks black.
#if defined(__linux__) && __has_include(<X11/Xlib.h>)
void KeepDesktopComposited(SDL_Window* window);
#else
inline void KeepDesktopComposited(SDL_Window*) {
}
#endif
} // namespace Fast
