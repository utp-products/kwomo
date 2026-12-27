#pragma once
// What kWomo looks like, and the text files that say so. skins/ has the ones that come with it.

#include <SDL3/SDL_pixels.h>

#include <string>
#include <vector>

namespace kwomo {

struct Look {                                    // to begin with, what a skin gets for anything it leaves out
    SDL_Color back{0x14, 0x10, 0x0c, 255}, panel{0x1f, 0x19, 0x13, 255}, line{0x4a, 0x3b, 0x2b, 255};
    SDL_Color text{0xff, 0xde, 0xad, 255}, soft{0xc4, 0xaa, 0x85, 255}, accent{0xd4, 0x99, 0x5a, 255}, onAccent{0x14, 0x10, 0x0c, 255};
    SDL_Color glass{0x04, 0x10, 0x0f, 255}, lit{0x8f, 0xf5, 0xdc, 255}, warm{0xff, 0xb3, 0x5c, 255}, unlit{0x2c, 0x5a, 0x51, 255}, dark{0x12, 0x34, 0x30, 255};
    enum Gear { Bars, Needles, Tuner, Cassette, Reels, Boombox, Disc, Pocket } gear = Bars;
    SDL_Color dial{0xf6, 0xe3, 0xb4, 255}, dialEdge{0xd8, 0xa4, 0x52, 255}, ink{0x2a, 0x1c, 0x10, 255}, needle{0x14, 0x12, 0x10, 255}, red{0xb8, 0x2a, 0x18, 255};
    float zero = -6;                             // how loud 0 VU is, in dB below the loudest there is
};

struct Skin {
    std::string name, text, file;                // no file if it's built in
    Look look;
    std::string trouble;                         // the first line that made no sense, if one didn't
};

// Lines of "thing = value". Things it doesn't know are passed over, so a newer skin still works in an older kWomo.
Skin readSkin(const std::string& text);

// The ones built in, then any .txt files in this folder. One with the same name as a built-in takes its place.
std::vector<Skin> findSkins(const std::string& folder);

} // namespace kwomo
