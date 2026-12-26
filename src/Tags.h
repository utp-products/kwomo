#pragma once
// Reads the title, artist and album a file carries: ID3 in MP3, comments in FLAC, INFO in WAV. Never writes.

#include <string>

namespace kwomo {

struct Tags {
    std::string title, artist, album;
    bool empty() const { return title.empty() && artist.empty() && album.empty(); }
};

Tags readTags(const std::string& path);

} // namespace kwomo
