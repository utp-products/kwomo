#include "App.h"
#include "Instance.h"
#include "Modules.h"
#include "Programs.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#ifdef _WIN32
#include <windows.h>
#endif

// Where a later launch finds the one that's running: one for each person signed in.
static std::string meetingPlace() {
#ifdef _WIN32
    wchar_t name[257] = L"";
    DWORD n = 257, session = 0;
    GetUserNameW(name, &n);
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    return "kwomo-" + std::filesystem::path(name).u8string() + "-" + std::to_string(session);
#else
    if (const char* run = SDL_getenv("XDG_RUNTIME_DIR")) return run;
    char* p = SDL_GetPrefPath(nullptr, "kwomo");
    const std::string s = p ? p : "";
    SDL_free(p);
    return s;
#endif
}

int main(int argc, char** argv) {
#ifdef _WIN32
    // A program with a window gets no terminal of its own. Use the one it was started from, unless it's being sent elsewhere.
    if (argc > 1 && !GetStdHandle(STD_OUTPUT_HANDLE) && AttachConsole(ATTACH_PARENT_PROCESS)) {
        std::freopen("CONOUT$", "w", stdout);
        std::freopen("CONOUT$", "w", stderr);
        SetConsoleOutputCP(CP_UTF8);
    }
#endif
    std::vector<std::string> files;
    bool another = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--version")) { std::puts("kWomo " KWOMO_VERSION); return 0; }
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
            std::puts("kwomo [files, folders or playlists]\n\nWith nothing named, it opens the list you had last time.\nIf kWomo is already running, it gets what you name; --new opens a second window.\n--modules lists the modules it found.");
            return 0;
        }
        if (!std::strcmp(argv[i], "--new")) { another = true; continue; }
        files.push_back(argv[i]);
    }
    kwomo::Instance instance;
    if (!another) {
        std::vector<std::string> full;               // the running one may be in another folder
        for (const auto& f : files) {
            std::error_code ec;
            const auto at = std::filesystem::absolute(std::filesystem::u8path(f), ec);
            full.push_back(ec ? f : at.u8string());
        }
        if (instance.claim(meetingPlace(), full) == kwomo::Instance::Handed) return 0;
    }
    kwomo::App app;
    std::string why;
    if (!app.start(files, why)) {
        std::fprintf(stderr, "kWomo can't start: %s\n", why.c_str());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "kWomo can't start", why.c_str(), nullptr);
        return 1;
    }
    app.listen(instance);
    app.run();
    instance.stop();
    return 0;
}
