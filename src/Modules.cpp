#include "Modules.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <filesystem>
#include <set>

namespace fs = std::filesystem;

namespace kwomo {
namespace {

bool whole(const kwomo_decoder* d) {
    return !d || (d->size >= sizeof(kwomo_decoder) && d->extensions && d->open && d->read && d->seek && d->close);
}

Module load(const fs::path& p) {
    Module m;
    m.file = p.u8string();
    m.name = p.stem().u8string();
    SDL_SharedObject* lib = SDL_LoadObject(m.file.c_str());
    if (!lib) {
        // The system's own words lead with the path. What matters is which library went away.
        m.trouble = SDL_GetError();
        if (const size_t at = m.trouble.find(m.file + ": "); at != std::string::npos) m.trouble.erase(0, at + m.file.size() + 2);
        if (const size_t at = m.trouble.find(": cannot open shared object"); at != std::string::npos) m.trouble = "needs " + m.trouble.substr(0, at);
        return m;
    }
    const auto entry = reinterpret_cast<const kwomo_module_info* (*)()>(SDL_LoadFunction(lib, "kwomo_module"));
    const kwomo_module_info* i = entry ? entry() : nullptr;
    if (!i) m.trouble = "it isn't a kWomo module";
    else if (i->api != KWOMO_MODULE_API) m.trouble = "it was made for another version of kWomo";
    else if (i->size < sizeof(kwomo_module_info) || !i->name || !whole(i->decoder)) m.trouble = "part of it is missing";
    if (!m.trouble.empty()) { SDL_UnloadObject(lib); return m; }
    m.name = i->name;
    if (i->about) m.about = i->about;
    m.decoder = i->decoder;
    return m;
}

std::vector<Module> loadAll() {
#if defined(_WIN32)
    const char* ending = ".dll";
#else
    const char* ending = ".so";                  // CMake calls modules that on macOS too
#endif
    std::vector<Module> all;
    std::set<std::string> have;                  // the same one in two places: the first wins
    for (const std::string& place : modulePlaces()) {
        std::error_code ec;
        std::vector<fs::path> found;
        for (fs::directory_iterator it(fs::u8path(place), ec), end; !ec && it != end; it.increment(ec))
            if (it->path().extension() == ending) found.push_back(it->path());
        std::sort(found.begin(), found.end());
        for (const fs::path& p : found) {
            if (have.count(p.filename().u8string())) continue;
            Module m = load(p);
            if (m.trouble.empty()) have.insert(p.filename().u8string());
            all.push_back(std::move(m));
        }
    }
    return all;
}

} // namespace

std::vector<std::string> modulePlaces() {
    std::vector<fs::path> places;
    if (const char* only = SDL_getenv("KWOMO_MODULES")) places.push_back(fs::u8path(only));   // for trying one out
    else {
        if (char* pref = SDL_GetPrefPath(nullptr, "kwomo")) { places.push_back(fs::u8path(pref) / "modules"); SDL_free(pref); }
        if (const char* base = SDL_GetBasePath()) {
            places.push_back(fs::u8path(base) / "modules");
            places.push_back(fs::u8path(base) / ".." / "lib" / "kwomo" / "modules");
        }
#ifdef KWOMO_MODULE_DIR
        places.push_back(fs::u8path(KWOMO_MODULE_DIR));
#endif
    }
    std::vector<std::string> out;
    for (const fs::path& p : places) out.push_back(p.u8string());
    return out;
}

const std::vector<Module>& modules() {
    static const std::vector<Module> all = loadAll();
    return all;
}

} // namespace kwomo
