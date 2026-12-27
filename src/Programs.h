#pragma once
// Modules that are programs of their own, in any language. kWomo starts one, tells it what's playing and does what it asks,
// a line of JSON at a time. modules/README.md has the whole conversation.

#include "Playlist.h"

#include <SDL3/SDL_process.h>

#include <functional>
#include <string>
#include <vector>

namespace kwomo {

struct ProgramInfo {
    std::string id;                              // the name of its folder
    std::string folder, name, about;
    std::vector<std::string> run;                // the program and what follows it
    std::string sends, reaches;                  // what it says leaves the computer, and the sites it says it goes to
    bool limited = false;                        // it's a script, and gets only what module.txt asks for
    std::string trouble;                         // why it can't be run, if it can't
    std::string told() const { return sends.empty() && reaches.empty() ? "" : sends + " > " + reaches; }     // what you said yes to
};

// Every folder with a module.txt in it, by name. The first with a name wins, and your own come first.
std::vector<ProgramInfo> findPrograms();
std::vector<ProgramInfo> findPrograms(const std::vector<std::string>& places);

// What a module is told about a song, without the brackets, and a page of the list from there on.
std::string aboutSong(const Track& t, double seconds);
std::string listLine(const Playlist& list, double from);

class Program {
public:
    Program() = default;
    ~Program() { stop(); }
    Program(const Program&) = delete;
    Program& operator=(const Program&) = delete;

    bool start(const ProgramInfo& what, std::string& why);
    void send(const std::string& line);          // never waits
    // Passes on whatever it has said since. False once it has gone, or has to: then why() says so.
    bool listen(const std::function<void(const std::string&)>& heard);
    const std::string& why() const { return why_; }
    void stop();                                 // asks first. It has a moment to finish

private:
    void flush();
    SDL_Process* process_ = nullptr;
    std::string out_, in_, why_;
};

} // namespace kwomo
