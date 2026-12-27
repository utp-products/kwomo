#pragma once
// A second wall, kept by the system and not by us, in case a script finds a hole in the first.

#include <string>

namespace kwomo {

// From here on this program can write only in `own`, and can't start another. Unless `online`, it can't go online either.
// True if there's a fence. Does what the system can: Linux from 5.13 (6.7 for the last part), and on Windows only the part about other programs.
bool fence(const std::string& own, bool online);

} // namespace kwomo
