#pragma once
// Finds the modules that load into kWomo and keeps them. The socket itself is include/kwomo_module.h.

#include "../include/kwomo_module.h"

#include <string>
#include <vector>

namespace kwomo {

struct Module {
    std::string file, name, about;
    const kwomo_decoder* decoder = nullptr;
    std::string trouble;           // why it didn't load, if it didn't
};

// Loaded the first time anyone asks, and never unloaded. Safe from any thread.
const std::vector<Module>& modules();

std::vector<std::string> modulePlaces();          // the folders to look in, yours first

} // namespace kwomo
