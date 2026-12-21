#pragma once

#include <cstdint>
#include <functional>
#include <vector>

namespace Fast {

// Taking a picture of the game, without the menu and anything else drawn over it. While `width` isn't 0 the game
// is drawn at that size instead of the window's; once `ready` is set, the next finished frame goes to `done`.
struct PictureRequest {
    uint32_t width = 0, height = 0;
    bool ready = false;
    // RGBA, top row first, width * height * 4 bytes; empty when this backend can't.
    std::function<void(std::vector<uint8_t>&& rgba, uint32_t width, uint32_t height)> done;
};

PictureRequest& GetPictureRequest();

// Filming it: the same, picture after picture. While `width` isn't 0 the game is drawn at that size, unless a
// PictureRequest asks for another.
struct FilmRequest {
    uint32_t width = 0, height = 0;
    // Asked once for every picture drawn: which number it gets in the film, or -1 to leave it out.
    std::function<int64_t()> next;
    // RGBA, top row first, only good during the call. A few pictures later than it was drawn, so the graphics card is
    // never waited for. Null when this backend can't.
    std::function<void(const uint8_t* rgba, int64_t number)> picture;
    // Set to stop: the pictures still on their way are handed over, then `ended` is called and all of this is empty.
    bool ending = false;
    std::function<void()> ended;
};

FilmRequest& GetFilmRequest();

// Set while pictures are held to 60 a second (filming, photo mode): the screen then times them, not the game's clock.
inline bool& ScreenSetsPace() {
    static bool sPaced = false;
    return sPaced;
}

} // namespace Fast
