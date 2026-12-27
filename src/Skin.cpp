#include "Skin.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

namespace fs = std::filesystem;

namespace kwomo {

extern const char* const kSkins[];               // made from skins/ when kWomo is built; ends with a null

namespace {

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool color(const std::string& s, SDL_Color& out) {   // #3fd0b2, or #fff for short
    if ((s.size() != 7 && s.size() != 4) || s[0] != '#') return false;
    unsigned v[6];
    for (size_t i = 1; i < s.size(); ++i) {
        const char c = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
        if (c >= '0' && c <= '9') v[i - 1] = static_cast<unsigned>(c - '0');
        else if (c >= 'a' && c <= 'f') v[i - 1] = static_cast<unsigned>(c - 'a' + 10);
        else return false;
    }
    const auto two = [&](int i) { return static_cast<Uint8>(s.size() == 4 ? v[i] * 17 : v[2 * i] * 16 + v[2 * i + 1]); };
    out = {two(0), two(1), two(2), 255};
    return true;
}

} // namespace

Skin readSkin(const std::string& text) {
    Skin s;
    s.text = text;
    const std::pair<const char*, SDL_Color*> things[] = {
        {"background", &s.look.back}, {"panel", &s.look.panel}, {"line", &s.look.line}, {"text", &s.look.text},
        {"quiet text", &s.look.soft}, {"highlight", &s.look.accent}, {"highlight text", &s.look.onAccent}, {"display", &s.look.glass},
        {"display text", &s.look.lit}, {"lamp", &s.look.warm}, {"unlit", &s.look.unlit}, {"meter off", &s.look.dark},
        {"dial", &s.look.dial}, {"dial edge", &s.look.dialEdge}, {"dial text", &s.look.ink}, {"needle", &s.look.needle}, {"dial red", &s.look.red}};
    std::istringstream in(text);
    std::string line;
    for (int n = 1; std::getline(in, line); ++n) {
        if (n == 1 && line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('=');
        const std::string key = lower(trim(line.substr(0, eq))), value = eq == std::string::npos ? "" : trim(line.substr(eq + 1));
        if (key == "name") { s.name = value.substr(0, 40); continue; }
        if (key == "gear") {
            static const char* const kinds[] = {"bars", "needles", "tuner", "cassette", "reels", "boombox", "cd", "pocket"};
            const auto k = std::find(std::begin(kinds), std::end(kinds), lower(value));
            if (k != std::end(kinds)) s.look.gear = static_cast<Look::Gear>(k - std::begin(kinds));
            else if (s.trouble.empty()) s.trouble = "line " + std::to_string(n) + ", gear isn't bars, needles, tuner, cassette, reels, boombox, cd or pocket";
            continue;
        }
        if (key == "zero vu") {
            char* end = nullptr;
            const double v = std::strtod(value.c_str(), &end);
            if (!value.empty() && !*end && v >= -30 && v <= 0) s.look.zero = static_cast<float>(v);
            else if (s.trouble.empty()) s.trouble = "line " + std::to_string(n) + ", zero vu isn't a number from -30 to 0";
            continue;
        }
        const auto t = std::find_if(std::begin(things), std::end(things), [&](const auto& k) { return key == k.first; });
        const bool fine = eq != std::string::npos && (t == std::end(things) || color(value, *t->second));
        if (!fine && s.trouble.empty()) s.trouble = "line " + std::to_string(n) + ", " + key + (eq == std::string::npos ? " has no =" : " isn't a color like #3fd0b2");
    }
    return s;
}

std::vector<Skin> findSkins(const std::string& folder) {
    std::vector<Skin> all, own;
    for (const char* const* t = kSkins; *t; ++t) all.push_back(readSkin(*t));
    std::error_code ec;
    if (!folder.empty())
        for (fs::directory_iterator it(fs::u8path(folder), ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            if (lower(it->path().extension().u8string()) != ".txt" || !it->is_regular_file(e2) || it->file_size(e2) > 65536) continue;
            std::ifstream in(it->path(), std::ios::binary);
            Skin s = readSkin(std::string(std::istreambuf_iterator<char>(in), {}));
            s.file = it->path().u8string();
            if (s.name.empty()) s.name = it->path().stem().u8string();
            own.push_back(std::move(s));
        }
    std::sort(own.begin(), own.end(), [](const Skin& a, const Skin& b) { return lower(a.name) != lower(b.name) ? lower(a.name) < lower(b.name) : a.file < b.file; });
    for (Skin& s : own) {
        const auto same = std::find_if(all.begin(), all.end(), [&](const Skin& k) { return k.file.empty() && lower(k.name) == lower(s.name); });
        if (same != all.end()) *same = std::move(s);
        else all.push_back(std::move(s));
    }
    return all;
}

} // namespace kwomo
