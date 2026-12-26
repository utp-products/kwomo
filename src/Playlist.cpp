#include "Playlist.h"

#include "Decoder.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace kwomo {
namespace {

bool isList(const fs::path& p) {
    std::string e = p.extension().u8string();
    for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e == ".m3u" || e == ".m3u8";
}

// "2 b" before "10 a", the way a person would file them.
bool natural(const std::string& a, const std::string& b) {
    size_t i = 0, j = 0;
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    while (i < a.size() && j < b.size()) {
        if (digit(a[i]) && digit(b[j])) {
            size_t si = i, sj = j;
            while (si < a.size() && a[si] == '0') ++si;
            while (sj < b.size() && b[sj] == '0') ++sj;
            size_t ei = si, ej = sj;
            while (ei < a.size() && digit(a[ei])) ++ei;
            while (ej < b.size() && digit(b[ej])) ++ej;
            if (ei - si != ej - sj) return ei - si < ej - sj;
            const int c = a.compare(si, ei - si, b, sj, ej - sj);
            if (c) return c < 0;
            i = ei; j = ej;
        } else {
            const int x = std::tolower(static_cast<unsigned char>(a[i])), y = std::tolower(static_cast<unsigned char>(b[j]));
            if (x != y) return x < y;
            ++i; ++j;
        }
    }
    if (a.size() - i != b.size() - j) return a.size() - i < b.size() - j;
    return a < b;
}

} // namespace

int Playlist::find(unsigned id) const {
    for (int i = 0; i < size(); ++i) if (at(i).id == id) return i;
    return -1;
}

int Playlist::addFile(const std::string& path) {
    Track t;
    t.path = path;
    t.title = fs::u8path(path).stem().u8string();
    t.id = next_++;
    tracks_.push_back(std::move(t));
    return 1;
}

int Playlist::add(const std::string& path) {
    std::error_code ec;
    const fs::path p = fs::absolute(fs::u8path(path), ec).lexically_normal();
    if (fs::is_directory(p, ec)) {
        std::vector<std::string> found;
        for (fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            const std::string f = it->path().u8string();
            if (it->is_regular_file(e2) && looksPlayable(f)) found.push_back(f);
        }
        std::sort(found.begin(), found.end(), natural);
        for (const auto& f : found) addFile(f);
        return static_cast<int>(found.size());
    }
    if (isList(p)) return addList(p.u8string(), 0);
    return fs::exists(p, ec) ? addFile(p.u8string()) : 0;
}

int Playlist::addList(const std::string& path, int depth) {
    if (depth > 4) return 0;                     // a list that includes itself
    std::ifstream in(fs::u8path(path), std::ios::binary);
    const fs::path folder = fs::u8path(path).parent_path();
    std::string line, title;
    double seconds = 0;
    int added = 0;
    bool first = true;
    while (std::getline(in, line)) {
        if (first && line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
        first = false;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty()) continue;
        if (line.compare(0, 8, "#EXTINF:") == 0) {
            seconds = std::max(0.0, std::atof(line.c_str() + 8));
            const size_t comma = line.find(',');
            title = comma == std::string::npos ? "" : line.substr(comma + 1);
            continue;
        }
        if (line[0] == '#') continue;
#ifndef _WIN32
        std::replace(line.begin(), line.end(), '\\', '/');   // lists written on Windows
#endif
        fs::path p = fs::u8path(line);
        if (p.is_relative()) p = folder / p;
        p = p.lexically_normal();
        if (isList(p)) { added += addList(p.u8string(), depth + 1); }
        else {
            // Kept even if it's missing: the drive may only be unplugged.
            added += addFile(p.u8string());
            if (!title.empty()) tracks_.back().title = title;
            tracks_.back().seconds = seconds;
        }
        title.clear();
        seconds = 0;
    }
    return added;
}

void Playlist::remove(int i) {
    if (i >= 0 && i < size()) tracks_.erase(tracks_.begin() + i);
}

void Playlist::move(int from, int to) {
    if (from < 0 || to < 0 || from >= size() || to >= size() || from == to) return;
    const auto b = tracks_.begin();
    if (from < to) std::rotate(b + from, b + from + 1, b + to + 1);
    else std::rotate(b + to, b + from, b + from + 1);
}

double Playlist::seconds() const {
    double s = 0;
    for (const auto& t : tracks_) s += t.seconds;
    return s;
}

bool Playlist::save(const std::string& path) const {
    std::error_code ec;
    const fs::path target = fs::absolute(fs::u8path(path), ec), folder = target.parent_path();
    fs::path part = target;
    part += ".part";                             // so a full disk can't eat the old list
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        out << "#EXTM3U\n";
        for (const auto& t : tracks_) {
            const fs::path p = fs::u8path(t.path);
            const fs::path rel = p.lexically_relative(folder);
            const bool inside = !rel.empty() && *rel.begin() != "..";
            out << "#EXTINF:" << (t.seconds > 0 ? static_cast<long>(t.seconds + 0.5) : -1) << ',' << t.title << '\n'
                << (inside ? rel : p).generic_u8string() << '\n';
        }
        out.flush();
        if (!out) { out.close(); fs::remove(part, ec); return false; }
    }
    fs::rename(part, target, ec);
    if (ec) { std::error_code e2; fs::remove(part, e2); return false; }
    return true;
}

} // namespace kwomo
