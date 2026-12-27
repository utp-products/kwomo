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

std::string extension(const fs::path& p) {
    std::string e = p.extension().u8string();
    for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e;
}
bool isM3u(const fs::path& p) { const std::string e = extension(p); return e == ".m3u" || e == ".m3u8"; }
bool isXspf(const fs::path& p) { return extension(p) == ".xspf"; }
bool isStream(const std::string& s) { return s.find("://") != std::string::npos; }

// ---- the little XML that XSPF needs

std::string unescape(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        const size_t end = s[i] == '&' ? s.find(';', i) : std::string::npos;
        if (end == std::string::npos || end - i > 10) { out += s[i]; continue; }
        const std::string e = s.substr(i + 1, end - i - 1);
        if (e == "amp") out += '&';
        else if (e == "lt") out += '<';
        else if (e == "gt") out += '>';
        else if (e == "quot") out += '"';
        else if (e == "apos") out += '\'';
        else if (e.size() > 1 && e[0] == '#') {
            const unsigned long c = e[1] == 'x' || e[1] == 'X' ? std::strtoul(e.c_str() + 2, nullptr, 16) : std::strtoul(e.c_str() + 1, nullptr, 10);
            if (c < 0x80) out += static_cast<char>(c);
            else if (c < 0x800) { out += static_cast<char>(0xC0 | c >> 6); out += static_cast<char>(0x80 | (c & 63)); }
            else if (c < 0x10000) { out += static_cast<char>(0xE0 | c >> 12); out += static_cast<char>(0x80 | (c >> 6 & 63)); out += static_cast<char>(0x80 | (c & 63)); }
            else if (c < 0x110000) { out += static_cast<char>(0xF0 | c >> 18); out += static_cast<char>(0x80 | (c >> 12 & 63)); out += static_cast<char>(0x80 | (c >> 6 & 63)); out += static_cast<char>(0x80 | (c & 63)); }
        } else { out += s[i]; continue; }
        i = end;
    }
    return out;
}

std::string escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (static_cast<unsigned char>(c) >= 32 || c == '\t') out += c;
    }
    return out;
}

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

std::string fromUri(const std::string& s) {
    const auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; };
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && hex(s[i + 1]) >= 0 && hex(s[i + 2]) >= 0) { out += static_cast<char>(hex(s[i + 1]) * 16 + hex(s[i + 2])); i += 2; }
        else out += s[i];
    }
    return out;
}

std::string toUri(const std::string& s) {
    static const char* digits = "0123456789ABCDEF";
    std::string out;
    for (char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (std::isalnum(u) && u < 128) out += c;
        else if (std::string("-._~/!$'()*+,=:@").find(c) != std::string::npos) out += c;
        else { out += '%'; out += digits[u >> 4]; out += digits[u & 15]; }
    }
    return out;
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
    for (int i = near_; i < size() && i < near_ + 2; ++i) if (at(i).id == id) return near_ = i;
    for (int i = 0; i < size(); ++i) if (at(i).id == id) return near_ = i;
    return -1;
}

int Playlist::add(Playlist&& other) {
    if (tracks_.empty()) name_ = other.name_;
    const int n = other.size();
    for (Track& t : other.tracks_) { t.id = next_++; tracks_.push_back(std::move(t)); }
    other.tracks_.clear();
    return n;
}

int Playlist::addFile(const std::string& path) {
    Track t;
    t.path = path;
    t.title = isStream(path) ? path : fs::u8path(path).stem().u8string();
    t.id = next_++;
    tracks_.push_back(std::move(t));
    return 1;
}

int Playlist::add(const std::string& path) {
    std::error_code ec;
    const fs::path p = fs::absolute(fs::u8path(path), ec).lexically_normal();
    if (fs::is_directory(p, ec)) {
        std::vector<std::string> found;
        for (fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end && !stopped(); it.increment(ec)) {
            std::error_code e2;
            const std::string f = it->path().u8string();
            if (it->is_regular_file(e2) && looksPlayable(f)) found.push_back(f);
        }
        std::sort(found.begin(), found.end(), natural);
        for (const auto& f : found) addFile(f);
        return static_cast<int>(found.size());
    }
    if (isXspf(p)) return addXspf(p.u8string());
    if (isM3u(p)) return addM3u(p.u8string(), 0);
    return fs::exists(p, ec) ? addFile(p.u8string()) : 0;
}

int Playlist::addM3u(const std::string& path, int depth) {
    if (depth > 4) return 0;                     // a list that includes itself
    std::ifstream in(fs::u8path(path), std::ios::binary);
    const fs::path folder = fs::u8path(path).parent_path();
    std::string line, title;
    double seconds = 0;
    int added = 0;
    bool first = true;
    const bool fresh = tracks_.empty() && depth == 0;
    if (fresh) name_.clear();
    while (!stopped() && std::getline(in, line)) {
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
        if (fresh && !line.compare(0, 10, "#PLAYLIST:")) name_ = trim(line.substr(10));
        if (line[0] == '#') continue;
#ifndef _WIN32
        std::replace(line.begin(), line.end(), '\\', '/');   // lists written on Windows
#endif
        fs::path p = fs::u8path(line);
        if (isStream(line)) { addFile(line); ++added; if (!title.empty()) tracks_.back().title = title; title.clear(); seconds = 0; continue; }
        if (p.is_relative()) p = folder / p;
        p = p.lexically_normal();
        if (isM3u(p)) { added += addM3u(p.u8string(), depth + 1); }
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

int Playlist::addXspf(const std::string& path) {
    std::ifstream in(fs::u8path(path), std::ios::binary);
    const std::string x((std::istreambuf_iterator<char>(in)), {});
    const fs::path folder = fs::u8path(path).parent_path();
    Track t;
    std::string text;
    std::vector<std::string> inside;             // the tags we're in
    int added = 0;
    const bool fresh = tracks_.empty();
    if (fresh) name_.clear();
    const auto full = [&](const std::string& s) { const fs::path p = fs::u8path(s); return (p.is_relative() ? folder / p : p).lexically_normal(); };
    for (size_t i = 0; i < x.size() && !stopped();) {
        if (x[i] != '<') {
            const size_t next = std::min(x.find('<', i), x.size());
            text += unescape(x.substr(i, next - i));
            i = next;
            continue;
        }
        const auto past = [&](const char* mark, size_t from) { const size_t e = x.find(mark, from); return e == std::string::npos ? x.size() : e + std::string(mark).size(); };
        if (!x.compare(i, 9, "<![CDATA[")) { const size_t e = past("]]>", i); text += x.substr(i + 9, e - i - 9 - std::min<size_t>(3, e - i - 9)); i = e; continue; }
        if (!x.compare(i, 4, "<!--")) { i = past("-->", i); continue; }
        if (!x.compare(i, 2, "<?") || !x.compare(i, 2, "<!")) { i = past(">", i); continue; }
        const size_t e = past(">", i);
        const bool closing = i + 1 < x.size() && x[i + 1] == '/', alone = e >= 2 && x[e - 2] == '/';
        const size_t from = i + (closing ? 2 : 1);
        const std::string name = x.substr(from, x.find_first_of(" \t\r\n/>", from) - from);
        i = e;
        if (alone) continue;
        if (!closing) {
            inside.push_back(name);
            text.clear();
            if (name == "track") t = Track();
            continue;
        }
        if (inside.empty()) continue;
        inside.pop_back();
        const bool ours = !inside.empty() && inside.back() == "track";      // not something of the same name deeper in
        const std::string value = trim(text);
        text.clear();
        if (ours && name == "location" && t.path.empty()) t.path = value;
        else if (ours && name == "title") t.title = value;
        else if (ours && name == "creator") t.artist = value;
        else if (ours && name == "album") t.album = value;
        else if (ours && name == "duration") t.seconds = std::max(0.0, std::atof(value.c_str()) / 1000);
        else if (ours && name == "trackNum") t.number = std::max(0, std::atoi(value.c_str()));
        else if (ours && name == "image" && !value.empty()) t.image = isStream(value) ? value : full(fromUri(value)).u8string();
        else if (fresh && name == "title" && inside.size() == 1) name_ = value;
        else if (name == "track" && !t.path.empty()) {
            std::string where = t.path;
            if (!where.compare(0, 5, "file:")) {
                where = fromUri(where.substr(5));
                if (!where.compare(0, 2, "//")) where.erase(0, std::min(where.find('/', 2), where.size()));
#ifdef _WIN32
                if (where.size() > 2 && where[0] == '/' && where[2] == ':') where.erase(0, 1);
                where = fs::u8path(where).make_preferred().u8string();
#endif
            } else if (!isStream(where)) {
                // Meant to be written the web's way, with %20 for a space, but not every player does. Believe the disk.
                std::error_code ec;
                fs::path p = full(where);
                if (!fs::exists(p, ec)) p = full(fromUri(where));
                where = p.u8string();
            }
            addFile(where);
            Track& mine = tracks_.back();
            if (!t.title.empty()) mine.title = t.title;
            mine.artist = t.artist;
            mine.album = t.album;
            mine.seconds = t.seconds;
            mine.number = t.number;
            mine.image = t.image;
            ++added;
        }
    }
    return added;
}

int Playlist::repeats() const {
    int n = 0;
    for (int i = 1; i < size(); ++i) n += at(i).path == at(i - 1).path;
    return n;
}

int Playlist::clearRepeats(unsigned keep) {
    std::vector<Track> left;
    for (Track& t : tracks_) {
        if (left.empty() || left.back().path != t.path) { left.push_back(std::move(t)); continue; }
        if (t.id == keep) std::swap(left.back(), t);
        const unsigned id = t.id;
        aside_[id] = std::move(t);
    }
    const int gone = size() - static_cast<int>(left.size());
    tracks_ = std::move(left);
    return gone;
}

void Playlist::remove(const std::vector<int>& which) {
    std::vector<Track> left;
    left.reserve(tracks_.size());
    auto w = which.begin();
    for (int i = 0; i < size(); ++i) {
        while (w != which.end() && *w < i) ++w;
        if (w != which.end() && *w == i) aside_[at(i).id] = std::move(at(i));
        else left.push_back(std::move(at(i)));
    }
    tracks_ = std::move(left);
    if (tracks_.empty()) name_.clear();
}

void Playlist::gather(const std::vector<int>& which, int to, bool after) {
    if (to < 0 || to >= size() || std::binary_search(which.begin(), which.end(), to)) return;
    std::vector<Track> picked, all;
    for (const int i : which) if (i >= 0 && i < size()) picked.push_back(std::move(at(i)));
    all.reserve(tracks_.size());
    const auto put = [&] { for (Track& t : picked) all.push_back(std::move(t)); };
    for (int i = 0; i < size(); ++i) {
        if (i == to && !after) put();
        if (!std::binary_search(which.begin(), which.end(), i)) all.push_back(std::move(at(i)));
        if (i == to && after) put();
    }
    tracks_ = std::move(all);
}

void Playlist::clear() {
    for (Track& t : tracks_) aside_[t.id] = std::move(t);
    tracks_.clear();
    name_.clear();
}

std::vector<unsigned> Playlist::ids() const {
    std::vector<unsigned> out;
    out.reserve(tracks_.size());
    for (const Track& t : tracks_) out.push_back(t.id);
    return out;
}

void Playlist::restore(const std::vector<unsigned>& ids, const std::string& name) {
    clear();
    for (const unsigned id : ids) {
        const auto t = aside_.find(id);
        if (t == aside_.end()) continue;
        tracks_.push_back(std::move(t->second));
        aside_.erase(t);
    }
    name_ = name;
}

void Playlist::forget(const std::unordered_set<unsigned>& except) {
    for (auto t = aside_.begin(); t != aside_.end();) t = except.count(t->first) ? std::next(t) : aside_.erase(t);
}

Track* Playlist::any(unsigned id) {
    if (const int i = find(id); i >= 0) return &at(i);
    const auto t = aside_.find(id);
    return t == aside_.end() ? nullptr : &t->second;
}

double Playlist::seconds() const {
    double s = 0;
    for (const auto& t : tracks_) s += t.seconds;
    return s;
}

std::string fileUri(const std::string& path) {
    const std::string p = fs::u8path(path).generic_u8string();
    return (!p.empty() && p[0] == '/' ? "file://" : "file:///") + toUri(p);
}

bool Playlist::save(const std::string& path) const {
    std::error_code ec;
    const fs::path target = fs::absolute(fs::u8path(path), ec), folder = target.parent_path();
    fs::path part = target;
    part += ".part";                             // so a full disk can't eat the old list
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        const bool xspf = isXspf(target);
        if (xspf) {
            out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<playlist version=\"1\" xmlns=\"http://xspf.org/ns/0/\">\n";
            if (!name_.empty()) out << "  <title>" << escape(name_) << "</title>\n";
            out << "  <trackList>\n";
        } else {
            out << "#EXTM3U\n";
            if (!name_.empty()) out << "#PLAYLIST:" << name_ << '\n';
        }
        for (const auto& t : tracks_) {
            const fs::path p = fs::u8path(t.path);
            const fs::path rel = isStream(t.path) ? fs::path() : p.lexically_relative(folder);
            const bool inside = !rel.empty() && *rel.begin() != "..";
            const std::string where = isStream(t.path) ? t.path : (inside ? rel : p).generic_u8string();
            if (!xspf) {
                out << "#EXTINF:" << (t.seconds > 0 ? static_cast<long>(t.seconds + 0.5) : -1) << ',' << t.label() << '\n' << where << '\n';
                continue;
            }
            out << "    <track>\n      <location>" << escape(isStream(t.path) ? where : inside ? toUri(where) : fileUri(where)) << "</location>\n";
            if (!t.title.empty()) out << "      <title>" << escape(t.title) << "</title>\n";
            if (!t.artist.empty()) out << "      <creator>" << escape(t.artist) << "</creator>\n";
            if (!t.album.empty()) out << "      <album>" << escape(t.album) << "</album>\n";
            if (t.seconds > 0) out << "      <duration>" << static_cast<long>(t.seconds * 1000 + 0.5) << "</duration>\n";
            if (t.number > 0) out << "      <trackNum>" << t.number << "</trackNum>\n";
            if (!t.image.empty()) {
                const fs::path cover = fs::u8path(t.image).lexically_relative(folder);
                out << "      <image>" << escape(isStream(t.image) ? t.image : cover.empty() ? fileUri(t.image) : toUri(cover.generic_u8string())) << "</image>\n";
            }
            out << "    </track>\n";
        }
        if (xspf) out << "  </trackList>\n</playlist>\n";
        out.flush();
        if (!out) { out.close(); fs::remove(part, ec); return false; }
    }
    fs::rename(part, target, ec);
    if (ec) { std::error_code e2; fs::remove(part, e2); return false; }
    return true;
}

} // namespace kwomo
