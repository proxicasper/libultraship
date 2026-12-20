#if defined(__linux__) && __has_include(<X11/Xlib.h>)

// Apart from gfx_sdl2.cpp, as Xlib's names get in the way there.
#include <SDL2/SDL.h>
#include <SDL2/SDL_syswm.h>
#include <X11/Xatom.h>

#include "fast/backends/gfx_sdl_x11.h"

namespace Fast {

void KeepDesktopComposited(SDL_Window* window) {
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_X11) {
        return;
    }
    void* x11 = SDL_LoadObject("libX11.so.6"); // SDL has it loaded; asked for here so there's nothing more to link
    if (x11 == nullptr) {
        return;
    }
    const auto atom = (decltype(&XInternAtom))SDL_LoadFunction(x11, "XInternAtom");
    const auto change = (decltype(&XChangeProperty))SDL_LoadFunction(x11, "XChangeProperty");
    if (atom != nullptr && change != nullptr) {
        Display* display = info.info.x11.display;
        const long never = 2; // 1, which SDL asks for: always past the desktop. 0: as the desktop likes
        change(display, info.info.x11.window, atom(display, "_NET_WM_BYPASS_COMPOSITOR", False), XA_CARDINAL, 32,
               PropModeReplace, (const unsigned char*)&never, 1);
    }
    SDL_UnloadObject(x11);
}

} // namespace Fast

#endif
