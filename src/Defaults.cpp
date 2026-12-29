#include "Defaults.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace kwomo {
namespace defaults {

namespace fs = std::filesystem;

namespace {

const char* const kDefaults = "[Default Applications]";
const char* const kRemoved = "[Removed Associations]";

std::string env(const char* name, const std::string& otherwise) {
    const char* v = std::getenv(name);
    return v && *v ? v : otherwise;
}

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

std::vector<std::string> lines(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    for (std::string l; std::getline(in, l);) out.push_back(l);
    return out;
}

std::string join(const std::vector<std::string>& l) {
    std::string out;
    for (const auto& s : l) out += s + '\n';
    return out;
}

// The line that sets a type within a group, or -1.
int find(const std::vector<std::string>& l, const std::string& group, const std::string& type) {
    bool in = false;
    for (size_t i = 0; i < l.size(); ++i) {
        const std::string s = trim(l[i]);
        if (!s.empty() && s[0] == '[') in = s == group;
        else if (in) {
            const size_t eq = s.find('=');
            if (eq != std::string::npos && trim(s.substr(0, eq)) == type) return static_cast<int>(i);
        }
    }
    return -1;
}

std::string value(const std::string& line) { return trim(line.substr(line.find('=') + 1)); }

std::string first(const std::string& v) { return trim(v.substr(0, v.find(';'))); }

void put(std::vector<std::string>& l, const std::string& group, const std::string& type, const std::string& v) {
    const std::string line = type + '=' + v;
    if (const int at = find(l, group, type); at >= 0) { l[static_cast<size_t>(at)] = line; return; }
    for (size_t i = 0; i < l.size(); ++i)
        if (trim(l[i]) == group) { l.insert(l.begin() + static_cast<long>(i) + 1, line); return; }
    l.push_back(group);
    l.push_back(line);
}

bool read(const std::string& path, std::string& out) {
    std::error_code ec;
    out.clear();
    if (!fs::exists(fs::u8path(path), ec)) return !ec;
    std::ifstream in(fs::u8path(path), std::ios::binary);
    if (!in) return false;
    std::ostringstream all;
    all << in.rdbuf();
    out = all.str();
    return true;
}

} // namespace

const std::vector<std::string>& types(Kind k) {
    static const std::vector<std::string> songs{"audio/mpeg", "audio/flac", "audio/x-flac", "audio/wav", "audio/x-wav", "audio/vnd.wave"};
    static const std::vector<std::string> lists{"application/xspf+xml", "audio/x-mpegurl", "audio/mpegurl", "application/vnd.apple.mpegurl"};
    return k == Songs ? songs : lists;
}

std::string listPath() {
    const std::string home = env("HOME", "");
    const std::string config = env("XDG_CONFIG_HOME", home.empty() ? "" : home + "/.config");
    return config.empty() ? "" : config + "/mimeapps.list";
}

bool installed() {
    const std::string home = env("HOME", "");
    std::string dirs = env("XDG_DATA_HOME", home + "/.local/share") + ':' + env("XDG_DATA_DIRS", "/usr/local/share:/usr/share");
    std::istringstream in(dirs);
    std::error_code ec;
    for (std::string d; std::getline(in, d, ':');)
        if (!d.empty() && fs::exists(fs::u8path(d + "/applications/" + kId), ec)) return true;
    return false;
}

bool ours(const std::string& text, Kind k) {
    const auto l = lines(text);
    for (const auto& type : types(k)) {
        const int at = find(l, kDefaults, type);
        if (at < 0 || first(value(l[static_cast<size_t>(at)])) != kId) return false;
    }
    return true;
}

std::string take(const std::string& text, Kind k, std::map<std::string, std::string>& before) {
    auto l = lines(text);
    for (const auto& type : types(k)) {
        const int at = find(l, kDefaults, type);
        const std::string was = at < 0 ? "" : value(l[static_cast<size_t>(at)]);
        if (first(was) != kId) before[type] = was;
        put(l, kDefaults, type, std::string(kId) + ';');
        // Told never to use kWomo for it once: that no longer holds.
        if (const int no = find(l, kRemoved, type); no >= 0) {
            std::istringstream in(value(l[static_cast<size_t>(no)]));
            std::string left;
            for (std::string app; std::getline(in, app, ';');) if (!app.empty() && app != kId) left += app + ';';
            if (left.empty()) l.erase(l.begin() + no);
            else put(l, kRemoved, type, left);
        }
    }
    return join(l);
}

std::string giveBack(const std::string& text, Kind k, std::map<std::string, std::string>& before) {
    auto l = lines(text);
    for (const auto& type : types(k)) {
        const int at = find(l, kDefaults, type);
        const auto was = before.find(type);
        if (at >= 0 && first(value(l[static_cast<size_t>(at)])) == kId) {       // leave a later choice of yours alone
            if (was != before.end() && !was->second.empty()) l[static_cast<size_t>(at)] = type + '=' + was->second;
            else l.erase(l.begin() + at);
        }
        if (was != before.end()) before.erase(was);
    }
    return join(l);
}

bool ours(Kind k) {
    std::string text;
    return read(listPath(), text) && ours(text, k);
}

bool set(Kind k, bool on, std::map<std::string, std::string>& before, std::string& why) {
    const std::string path = listPath();
    std::string text;
    if (path.empty() || !read(path, text)) { why = "can't read mimeapps.list"; return false; }
    auto kept = before;
    const std::string now = on ? take(text, k, kept) : giveBack(text, k, kept);
    std::error_code ec;
    fs::path to = fs::u8path(path);
    fs::create_directories(to.parent_path(), ec);
    if (fs::is_symlink(to, ec)) to = fs::weakly_canonical(to, ec);        // write what it points to, not over the link
    fs::path beside = to;
    beside += ".kwomo";
    {
        std::ofstream out(beside, std::ios::binary);
        out << now;
        out.close();
        if (!out) { why = "can't write mimeapps.list"; fs::remove(beside, ec); return false; }
    }
    fs::rename(beside, to, ec);
    if (ec) { why = ec.message(); fs::remove(beside, ec); return false; }
    before = std::move(kept);
    return true;
}

} // namespace defaults
} // namespace kwomo
