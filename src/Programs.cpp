#include "Programs.h"

#include "Json.h"
#include "Modules.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace kwomo {
namespace {

constexpr size_t kMost = 4 << 20;                // the longest line, and the most that can wait for a module to read it

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// What runs a module written in Lua. It comes with kWomo.
std::string scriptRunner() {
#ifdef _WIN32
    const char* const name = "kwomo-script.exe";
#else
    const char* const name = "kwomo-script";
#endif
    std::vector<fs::path> places;
    if (const char* base = SDL_GetBasePath()) for (const char* where : {".", "../lib/kwomo"}) places.push_back(fs::u8path(base) / where / name);
#ifdef KWOMO_MODULE_DIR
    places.push_back(fs::u8path(KWOMO_MODULE_DIR) / ".." / name);
#endif
    std::error_code ec;
    for (const fs::path& p : places) if (fs::is_regular_file(p, ec)) return p.lexically_normal().u8string();
    return "";
}

ProgramInfo read(const fs::path& folder) {
    ProgramInfo p;
    std::string reads;
    std::error_code ec;
    p.id = folder.filename().u8string();
    p.folder = fs::absolute(folder, ec).lexically_normal().u8string();
    std::ifstream in(folder / "module.txt", std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        const size_t eq = line.find('=');
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        const std::string key = lower(trim(line.substr(0, eq))), value = trim(line.substr(eq + 1));
        if (key == "name") p.name = value.substr(0, 40);
        if (key == "about") p.about = value;
        if (key == "sends") p.sends = value.substr(0, 300);
        if (key == "reaches") p.reaches = value.substr(0, 200);
        if (key == "reads") reads = value.substr(0, 200);
        if (key == "run") {
            std::istringstream words(value);
            p.run.clear();
            for (std::string w; words >> w;) p.run.push_back(w);
        }
    }
    if (p.name.empty()) p.name = p.id;
    if (p.run.empty()) p.trouble = "its module.txt doesn't say what to run";
    else if (fs::u8path(p.run[0]).extension() == ".lua") {
        const std::string runner = scriptRunner();
        p.limited = true;
        p.run = {runner, p.folder, p.run[0], "--reaches", p.reaches, "--reads", reads};
        if (runner.empty()) p.trouble = "kwomo-script is missing, which runs it";
    }
    else if (const fs::path own = fs::u8path(p.folder) / fs::u8path(p.run[0]); fs::is_regular_file(own, ec)) p.run[0] = own.u8string();
    return p;
}

#ifndef _WIN32
bool canRun(const std::string& what) {           // by its path, or by name the way a terminal would find it
    const auto good = [](const std::string& p) { std::error_code ec; return fs::is_regular_file(p, ec) && access(p.c_str(), X_OK) == 0; };
    if (what.find('/') != std::string::npos) return good(what);
    const char* path = SDL_getenv("PATH");
    std::istringstream places(path ? path : "/usr/local/bin:/usr/bin:/bin");
    for (std::string place; std::getline(places, place, ':');) if (good(place + '/' + what)) return true;
    return false;
}
#endif

} // namespace

std::vector<ProgramInfo> findPrograms(const std::vector<std::string>& places) {
    std::vector<ProgramInfo> all;
    for (const std::string& place : places) {
        std::error_code ec;
        for (fs::directory_iterator it(fs::u8path(place), ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            const std::string id = it->path().filename().u8string();
            if (!fs::is_regular_file(it->path() / "module.txt", e2)) continue;
            if (std::none_of(all.begin(), all.end(), [&](const ProgramInfo& p) { return p.id == id; })) all.push_back(read(it->path()));
        }
    }
    std::sort(all.begin(), all.end(), [](const ProgramInfo& a, const ProgramInfo& b) { return lower(a.name) != lower(b.name) ? lower(a.name) < lower(b.name) : a.id < b.id; });
    return all;
}

std::vector<ProgramInfo> findPrograms() { return findPrograms(modulePlaces()); }

std::string aboutSong(const Track& t, double seconds) {
    char b[48];
    std::snprintf(b, sizeof b, "%.3f", std::max(0.0, seconds));
    return "\"path\":" + quoted(t.path) + ",\"title\":" + quoted(t.title) + ",\"artist\":" + quoted(t.artist)
        + ",\"album\":" + quoted(t.album) + ",\"seconds\":" + b;
}

std::string listLine(const Playlist& list, double from) {
    const int first = from > 0 ? static_cast<int>(std::min<double>(from, list.size())) : 0;
    uint64_t is = 14695981039346656037u;         // which songs, in which order: another number when either changes
    for (int i = 0; i < list.size(); ++i) is = (is ^ list.at(i).id) * 1099511628211u;
    char name[24];
    std::snprintf(name, sizeof name, "%016llx", static_cast<unsigned long long>(is));
    std::string s = std::string("{\"event\":\"list\",\"list\":\"") + name + "\",\"from\":" + std::to_string(first) + ",\"of\":" + std::to_string(list.size()) + ",\"songs\":[";
    for (int i = first; i < list.size() && i < first + 500 && s.size() < kMost / 8; ++i)
        s += (i > first ? ",{" : "{") + aboutSong(list.at(i), list.at(i).seconds) + '}';
    return s + "]}";
}

bool Program::start(const ProgramInfo& what, std::string& why) {
    stop();
    out_.clear();
    in_.clear();
    why_.clear();
    if (!what.trouble.empty()) { why = what.trouble; return false; }
    std::vector<const char*> args;
    bool there = true;
#ifndef _WIN32
    // SDL before 3.4 can't start a program in a folder of our choosing. This can, and nothing in it is read as shell.
    there = canRun(what.run[0]);
    for (const char* a : {"/bin/sh", "-c", "cd \"$0\" && exec \"$@\"", what.folder.c_str()}) args.push_back(a);
#endif
    for (const std::string& a : what.run) args.push_back(a.c_str());
    args.push_back(nullptr);
    const SDL_PropertiesID p = SDL_CreateProperties();
    SDL_SetPointerProperty(p, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args.data());
#ifdef _WIN32
    SDL_SetStringProperty(p, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, what.folder.c_str());
#endif
    SDL_SetNumberProperty(p, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(p, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(p, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_INHERITED);
    if (there) process_ = SDL_CreateProcessWithProperties(p);
    SDL_DestroyProperties(p);
    if (process_) return true;
    std::error_code ec;
    const fs::path first = fs::u8path(what.run[0]);
    why = first.is_absolute() && fs::exists(first, ec) ? first.filename().u8string() + " can't be run" : "it needs " + what.run[0];
    return false;
}

void Program::send(const std::string& line) {
    if (!process_ || !why_.empty()) return;
    out_ += line;
    out_ += '\n';
    flush();
    if (out_.size() > kMost) why_ = "it stopped listening";
}

void Program::flush() {
    SDL_IOStream* to = process_ ? SDL_GetProcessInput(process_) : nullptr;
    if (!to || out_.empty()) return;
    size_t done = 0;                             // if it has gone, listen() finds out
    while (done < out_.size()) {
        const size_t n = SDL_WriteIO(to, out_.data() + done, out_.size() - done);
        if (!n) break;
        done += n;
    }
    out_.erase(0, done);
}

bool Program::listen(const std::function<void(const std::string&)>& heard) {
    if (!process_) return false;
    flush();
    SDL_IOStream* from = SDL_GetProcessOutput(process_);
    char b[16384];
    bool gone = !from;
    for (int i = 0; from && i < 64 && why_.empty(); ++i) {      // however much it says, the player gets its turn
        const size_t n = SDL_ReadIO(from, b, sizeof b);
        if (!n) { gone = SDL_GetIOStatus(from) != SDL_IO_STATUS_NOT_READY; break; }
        in_.append(b, n);
        size_t at = 0;
        for (size_t end; (end = in_.find('\n', at)) != std::string::npos; at = end + 1) {
            const std::string line = trim(in_.substr(at, end - at));
            if (!line.empty()) heard(line);
        }
        in_.erase(0, at);
        if (in_.size() > kMost) why_ = "it said too much at once";
    }
    if (gone && why_.empty()) why_ = "it stopped";
    return why_.empty();
}

void Program::stop() {
    if (!process_) return;
    if (SDL_IOStream* to = SDL_GetProcessInput(process_)) SDL_CloseIO(to);
    bool done = false;
    for (int i = 0; !(done = SDL_WaitProcess(process_, false, nullptr)) && i < 40; ++i) SDL_Delay(10);
    if (!done) {
        SDL_KillProcess(process_, true);
        SDL_WaitProcess(process_, true, nullptr);
    }
    SDL_DestroyProcess(process_);
    process_ = nullptr;
}

} // namespace kwomo
