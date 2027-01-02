#pragma once
// Being the player that opens music, where the system keeps that in mimeapps.list (Linux and the BSDs).

#include <map>
#include <string>
#include <vector>

namespace kwomo {
namespace defaults {

enum Kind { Songs, Playlists };
constexpr const char* kId = "org.uncletallest.kwomo.desktop";

const std::vector<std::string>& types(Kind k);
std::string listPath();                          // your mimeapps.list; "" if there's no home to keep it in
bool installed();                                // the system knows kWomo, so it can be chosen

// Where one of your own files is kept: settings go with configuration, the last list with state. One still in data,
// where they were before 0.18.0, is used there until kwomo-move-files moves it. data ends in a slash.
enum Place { Config, State };
std::string userFile(Place place, const std::string& name, const std::string& data);
bool oldFiles(const std::string& data);          // some are still in data, with nothing in the way of moving them
bool moveOldFiles(const std::string& data, std::string& why);      // what kwomo-move-files does, from the menu

// On the text of a mimeapps.list. before: what each type said, to put back later.
bool ours(const std::string& text, Kind k);
std::string take(const std::string& text, Kind k, std::map<std::string, std::string>& before);
std::string giveBack(const std::string& text, Kind k, std::map<std::string, std::string>& before);

bool ours(Kind k);                               // the same, on your file
bool set(Kind k, bool on, std::map<std::string, std::string>& before, std::string& why);

} // namespace defaults
} // namespace kwomo
