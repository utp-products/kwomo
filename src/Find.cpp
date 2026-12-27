#include "Find.h"

#include <cctype>
#include <sstream>

namespace kwomo {
namespace {

// The letters from U+00C0 to U+017F, as someone without them on the keyboard would type them. Two spaces is no letter.
constexpr char kLatin[] =
    "a a a a a a aec e e e e i i i i d n o o o o o   o u u u u y thss"
    "a a a a a a aec e e e e i i i i d n o o o o o   o u u u u y thy "
    "a a a a a a c c c c c c c c d d d d e e e e e e e e e e g g g g "
    "g g g g h h h h i i i i i i i i i i ijijj j k k k l l l l l l l "
    "l l l n n n n n n n n n o o o o o o oeoer r r r r r s s s s s s "
    "s s t t t t t t u u u u u u u u u u u u w w y y y z z z z z z s ";
static_assert(sizeof kLatin == 2 * (0x180 - 0xC0) + 1);

void put(std::string& out, unsigned c) {
    if (c < 0x80) out += static_cast<char>(c);
    else if (c < 0x800) { out += static_cast<char>(0xC0 | c >> 6); out += static_cast<char>(0x80 | (c & 0x3F)); }
    else if (c < 0x10000) { out += static_cast<char>(0xE0 | c >> 12); out += static_cast<char>(0x80 | (c >> 6 & 0x3F)); out += static_cast<char>(0x80 | (c & 0x3F)); }
    else { out += static_cast<char>(0xF0 | c >> 18); out += static_cast<char>(0x80 | (c >> 12 & 0x3F)); out += static_cast<char>(0x80 | (c >> 6 & 0x3F)); out += static_cast<char>(0x80 | (c & 0x3F)); }
}

} // namespace

std::string plain(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        const unsigned char b = static_cast<unsigned char>(s[i]);
        if (b < 0x80) { out += static_cast<char>(b >= 'A' && b <= 'Z' ? b + 32 : b); ++i; continue; }
        const size_t n = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 0;
        if (!n || i + n > s.size()) { ++i; continue; }              // not UTF-8
        unsigned c = b & (0xFFu >> (n + 1));
        for (size_t k = 1; k < n; ++k) c = c << 6 | (static_cast<unsigned char>(s[i + k]) & 0x3Fu);
        i += n;
        if (c >= 0xC0 && c < 0x180) {
            const char* l = kLatin + 2 * (c - 0xC0);
            if (l[0] != ' ') out += l[0];
            if (l[1] != ' ') out += l[1];
        }
        else if (c >= 0x300 && c < 0x370) {}                       // an accent on its own
        else if (c == 0x2018 || c == 0x2019 || c == 0x2032) out += '\'';
        else if (c == 0x201C || c == 0x201D || c == 0x2033) out += '"';
        else if (c >= 0x2010 && c <= 0x2015) out += '-';
        else if (c == 0xA0) out += ' ';
        else if ((c >= 0x391 && c <= 0x3A9) || (c >= 0x410 && c <= 0x42F)) put(out, c + 0x20);     // Greek, Cyrillic
        else if (c >= 0x400 && c <= 0x40F) put(out, c + 0x50);
        else put(out, c);
    }
    return out;
}

std::vector<int> find(const Playlist& list, const std::string& words) {
    std::vector<std::string> all;
    std::istringstream in(plain(words));
    for (std::string w; in >> w;) all.push_back(w);
    std::vector<int> found;
    for (int i = 0; i < list.size(); ++i) {
        const Track& t = list.at(i);
#ifdef _WIN32
        const size_t slash = t.path.find_last_of("/\\");
#else
        const size_t slash = t.path.find_last_of('/');
#endif
        const std::string text = all.empty() ? "" : plain(t.artist + '\n' + t.title + '\n' + t.album + '\n' + t.path.substr(slash == std::string::npos ? 0 : slash + 1));
        bool yes = true;
        for (const std::string& w : all) if (text.find(w) == std::string::npos) { yes = false; break; }
        if (yes) found.push_back(i);
    }
    return found;
}

} // namespace kwomo
