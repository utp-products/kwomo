#include "App.h"
#include "Modules.h"
#include "Programs.h"

#include <SDL3/SDL_main.h>

#include <cstdio>
#include <cstring>

int main(int argc, char** argv) {
    std::vector<std::string> files;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--version")) { std::puts("kWomo 0.12.0"); return 0; }
        if (!std::strcmp(argv[i], "--modules")) {
            for (const kwomo::Module& m : kwomo::modules())
                std::printf("%s: %s\n    %s\n", m.name.c_str(), m.trouble.empty() ? m.about.c_str() : ("didn't load: " + m.trouble).c_str(), m.file.c_str());
            const auto programs = kwomo::findPrograms();
            for (const kwomo::ProgramInfo& p : programs)
                std::printf("%s: %s\n    %s\n", p.name.c_str(), p.trouble.empty() ? p.about.c_str() : ("can't run: " + p.trouble).c_str(), p.folder.c_str());
            if (kwomo::modules().empty() && programs.empty()) std::puts("No modules. kWomo plays MP3, FLAC and WAV by itself.");
            return 0;
        }
        if (!std::strcmp(argv[i], "--help")) {
            std::puts("kwomo [files, folders or playlists]\n\nWith nothing named, it opens the list you had last time.\n--modules lists the modules it found.");
            return 0;
        }
        files.push_back(argv[i]);
    }
    kwomo::App app;
    std::string why;
    if (!app.start(files, why)) {
        std::fprintf(stderr, "kWomo can't start: %s\n", why.c_str());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "kWomo can't start", why.c_str(), nullptr);
        return 1;
    }
    app.run();
    return 0;
}
