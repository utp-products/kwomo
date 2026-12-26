#include "Tags.h"

#include "File.h"
#include "Modules.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <memory>
#include <vector>

namespace kwomo {
namespace {

using Bytes = std::vector<unsigned char>;
constexpr size_t kMost = 1 << 20;                // no honest title is longer; pictures are skipped, not read

uint32_t be(const unsigned char* p, int n) { uint32_t v = 0; while (n--) v = v << 8 | *p++; return v; }
uint32_t le32(const unsigned char* p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24; }
uint32_t seven(const unsigned char* p) { return (p[0] & 127u) << 21 | (p[1] & 127u) << 14 | (p[2] & 127u) << 7 | (p[3] & 127u); }

void put(std::string& s, uint32_t c) {
    if (c < 0x80) s += static_cast<char>(c);
    else if (c < 0x800) { s += static_cast<char>(0xC0 | c >> 6); s += static_cast<char>(0x80 | (c & 63)); }
    else if (c < 0x10000) { s += static_cast<char>(0xE0 | c >> 12); s += static_cast<char>(0x80 | (c >> 6 & 63)); s += static_cast<char>(0x80 | (c & 63)); }
    else { s += static_cast<char>(0xF0 | (c >> 18 & 7)); s += static_cast<char>(0x80 | (c >> 12 & 63)); s += static_cast<char>(0x80 | (c >> 6 & 63)); s += static_cast<char>(0x80 | (c & 63)); }
}

bool isUtf8(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i++]);
        int more = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
        if (more < 0) return false;
        while (more--) if (i >= s.size() || (static_cast<unsigned char>(s[i++]) & 0xC0) != 0x80) return false;
    }
    return true;
}

// Old files say Latin-1 and mean all sorts of things. If it reads as UTF-8, it is.
std::string plain(const unsigned char* p, size_t n) {
    std::string s(reinterpret_cast<const char*>(p), n);
    if (isUtf8(s)) return s;
    std::string out;
    for (size_t i = 0; i < n; ++i) put(out, p[i]);
    return out;
}

// One line, no stray spaces or control characters. Several values become a list.
std::string tidy(std::string s) {
    while (!s.empty() && (s.back() == '\0' || std::isspace(static_cast<unsigned char>(s.back())))) s.pop_back();
    std::string out;
    for (char c : s) {
        if (c == '\0') { while (!out.empty() && out.back() == ' ') out.pop_back(); out += ", "; }
        else if (static_cast<unsigned char>(c) < 32 || c == 127) { if (!out.empty() && out.back() != ' ') out += ' '; }
        else if (c != ' ' || !out.empty()) out += c;
    }
    return out;
}

std::string id3Text(const Bytes& d) {
    if (d.size() < 2) return "";
    const unsigned char* p = d.data() + 1;
    size_t n = d.size() - 1;
    if (d[0] == 0) return tidy(plain(p, n));
    if (d[0] == 3) return tidy(plain(p, n));
    bool big = d[0] == 2;
    std::string s;
    for (size_t i = 0; i + 1 < n; i += 2) {
        uint32_t c = big ? be(p + i, 2) : static_cast<uint32_t>(p[i] | p[i + 1] << 8);
        if (c == 0xFFFE) { big = !big; continue; }
        if (c == 0xFEFF) continue;
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
            const uint32_t d2 = big ? be(p + i + 2, 2) : static_cast<uint32_t>(p[i + 2] | p[i + 3] << 8);
            if (d2 >= 0xDC00 && d2 < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (d2 - 0xDC00); i += 2; }
        }
        put(s, c >= 0xD800 && c < 0xE000 ? '?' : c);
    }
    return tidy(s);
}

Bytes resync(const Bytes& in) {                  // undo ID3's trick for hiding FF bytes from old players
    Bytes out;
    for (size_t i = 0; i < in.size(); ++i) {
        out.push_back(in[i]);
        if (in[i] == 0xFF && i + 1 < in.size() && in[i + 1] == 0) ++i;
    }
    return out;
}

// Starts with the file at an ID3v2 header. Leaves it just after the tag. False if there isn't one.
bool id3(File& f, Tags& t) {
    const int64_t start = f.tell();
    unsigned char h[10];
    if (f.read(h, 10) != 10 || std::memcmp(h, "ID3", 3) || h[3] < 2 || h[3] > 4) { f.seek(start); return false; }
    const int version = h[3];
    const int64_t end = start + 10 + seven(h + 6) + (h[5] & 0x10 ? 10 : 0);
    int64_t at = start + 10;
    if (h[5] & 0x40 && version > 2) {            // a second header we have no use for
        unsigned char x[4];
        if (f.read(x, 4) == 4) at += version == 4 ? seven(x) : be(x, 4) + 4;
    }
    const int idSize = version == 2 ? 3 : 4, headSize = version == 2 ? 6 : 10;
    while (at + headSize < end && f.seek(at)) {
        unsigned char x[10] = {};
        if (f.read(x, static_cast<size_t>(headSize)) != static_cast<size_t>(headSize) || !x[0]) break;
        const uint32_t size = version == 2 ? be(x + 3, 3) : version == 3 ? be(x + 4, 4) : seven(x + 4);
        if (at + headSize + static_cast<int64_t>(size) > end) break;
        const std::string id(reinterpret_cast<char*>(x), static_cast<size_t>(idSize));
        std::string* to = id == "TIT2" || id == "TT2" ? &t.title : id == "TPE1" || id == "TP1" ? &t.artist : id == "TALB" || id == "TAL" ? &t.album : nullptr;
        const bool packed = version == 4 ? x[9] & 0x0C : version == 3 && x[9] & 0xC0;      // compressed or encrypted
        if (to && size && size < kMost && !packed) {
            Bytes d(size);
            d.resize(f.read(d.data(), size));
            if (version == 4 && x[9] & 1 && d.size() > 4) d.erase(d.begin(), d.begin() + 4);
            if (h[5] & 0x80 || (version == 4 && x[9] & 2)) d = resync(d);
            *to = id3Text(d);
        }
        at += headSize + static_cast<int64_t>(size);
    }
    f.seek(end);
    return true;
}

void id3v1(File& f, Tags& t) {
    unsigned char b[128];
    if (!f.seek(-128, SEEK_END) || f.read(b, 128) != 128 || std::memcmp(b, "TAG", 3)) return;
    const auto field = [&](int from) {
        size_t n = 0;
        while (n < 30 && b[from + static_cast<int>(n)]) ++n;
        return tidy(plain(b + from, n));
    };
    if (t.title.empty()) t.title = field(3);
    if (t.artist.empty()) t.artist = field(33);
    if (t.album.empty()) t.album = field(63);
}

void flac(File& f, Tags& t) {
    for (;;) {
        unsigned char h[4];
        if (f.read(h, 4) != 4) return;
        const uint32_t size = be(h + 1, 3);
        if ((h[0] & 127) == 4) {
            Bytes d(size);
            d.resize(f.read(d.data(), size));
            size_t at = 0;
            const auto number = [&](uint32_t& v) { if (at + 4 > d.size()) return false; v = le32(&d[at]); at += 4; return true; };
            uint32_t n = 0, count = 0;
            if (!number(n) || n > d.size() - at) return;
            at += n;                             // who made the file
            if (!number(count)) return;
            while (count-- && number(n) && n <= d.size() - at) {
                const std::string s(reinterpret_cast<char*>(d.data()) + at, n);
                at += n;
                const size_t eq = s.find('=');
                if (eq == std::string::npos) continue;
                std::string k = s.substr(0, eq);
                for (char& c : k) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                std::string* to = k == "TITLE" ? &t.title : k == "ARTIST" ? &t.artist : k == "ALBUM" ? &t.album : nullptr;
                if (!to) continue;
                const std::string v = tidy(plain(reinterpret_cast<const unsigned char*>(s.data()) + eq + 1, s.size() - eq - 1));
                if (!v.empty()) *to = to->empty() ? v : *to + ", " + v;
            }
            return;
        }
        if (h[0] & 128 || !f.seek(size, SEEK_CUR)) return;
    }
}

void wav(File& f, Tags& t) {
    int64_t at = 12;
    unsigned char h[8];
    while (f.seek(at) && f.read(h, 8) == 8) {
        const uint32_t size = le32(h + 4);
        if (!std::memcmp(h, "id3 ", 4) || !std::memcmp(h, "ID3 ", 4)) id3(f, t);
        else if (!std::memcmp(h, "LIST", 4) && size >= 4 && size < kMost) {
            Bytes d(size);
            d.resize(f.read(d.data(), size));
            if (d.size() >= 4 && !std::memcmp(d.data(), "INFO", 4))
                for (size_t i = 4; i + 8 <= d.size();) {
                    const uint32_t n = le32(&d[i + 4]);
                    if (n > d.size() - i - 8) break;
                    std::string* to = !std::memcmp(&d[i], "INAM", 4) ? &t.title : !std::memcmp(&d[i], "IART", 4) ? &t.artist : !std::memcmp(&d[i], "IPRD", 4) ? &t.album : nullptr;
                    if (to && to->empty() && n) *to = tidy(plain(&d[i + 8], n));
                    i += 8 + n + (n & 1);
                }
        }
        at += 8 + static_cast<int64_t>(size) + (size & 1);
    }
}

} // namespace

Tags readTags(const std::string& path) {
    Tags t;
    File f;
    if (!f.open(path)) return t;
    const bool front = id3(f, t);
    unsigned char h[12] = {};
    const int64_t at = f.tell();
    const size_t n = f.read(h, 12);
    const bool ours = front || (n >= 4 && !std::memcmp(h, "fLaC", 4)) || (n == 12 && !std::memcmp(h + 8, "WAVE", 4))
                      || (n >= 2 && h[0] == 0xFF && (h[1] & 0xE0) == 0xE0);
    if (!ours)
        for (const Module& m : modules()) {
            auto g = std::make_unique<kwomo_tags>();
            if (!m.decoder || !m.decoder->tags || !m.decoder->tags(path.c_str(), g.get())) continue;
            g->title[sizeof g->title - 1] = g->artist[sizeof g->artist - 1] = g->album[sizeof g->album - 1] = 0;
            return {g->title, g->artist, g->album};
        }
    if (n >= 4 && !std::memcmp(h, "fLaC", 4)) {
        Tags own;                                // its own tags come first; an ID3 tag on the front fills any gaps
        f.seek(at + 4);
        flac(f, own);
        if (!own.title.empty()) t.title = own.title;
        if (!own.artist.empty()) t.artist = own.artist;
        if (!own.album.empty()) t.album = own.album;
    } else if (n == 12 && !front && !std::memcmp(h + 8, "WAVE", 4)) wav(f, t);
    else if (t.title.empty() || t.artist.empty()) id3v1(f, t);
    return t;
}

} // namespace kwomo
