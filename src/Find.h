#pragma once
// Finds tracks in a list by what you half remember of them.

#include "Playlist.h"

#include <string>
#include <vector>

namespace kwomo {

// Lower case, without accents or curly quotes, so "joga" finds "Jóga" and "dont" is one apostrophe from "Don’t".
std::string plain(const std::string& s);

// Which tracks have every word somewhere in the artist, title, album or file name, in list order. Nothing asked for finds all.
std::vector<int> find(const Playlist& list, const std::string& words);

} // namespace kwomo
