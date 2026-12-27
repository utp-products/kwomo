// kwomo-script runs a module written in Lua. The script gets the language and what is in the table below, and nothing else:
// no files, programs or internet of its own. kWomo starts one of these for each such module.
//
//   kwomo-script FOLDER FILE.lua [--reaches "host host"] [--reads "module module"]

#include "../Json.h"
#include "Fence.h"
#include "Net.h"

#include "../../third_party/lua/lauxlib.h"
#include "../../third_party/lua/lualib.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <unordered_set>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#include <shellapi.h>
#endif

namespace fs = std::filesystem;
using namespace kwomo;

namespace {

#include "Folds.h"

constexpr size_t kMost = 64 << 20;               // all the memory a script gets
constexpr size_t kPiece = 16 << 20;              // the most it can read or save at once
constexpr size_t kPageMost = 4 << 20;
constexpr int kStuck = 10;                       // seconds without a word to us, and it's stopped

fs::path folder;                                 // the module's
fs::path files;                                  // where it saves
std::string agent = "kWomo";
std::set<std::string> reaches, reads;

std::mutex m;
std::condition_variable news;
std::deque<Json> heard;
std::unordered_set<std::string> songs;           // every song it's been told about, less the ending

std::mutex mouth;
std::atomic<int64_t> busy{0};                    // since when the script has been running without us. 0 while it waits
bool fenced = false;
double skipped = 0;                              // only in tests: time that was passed over

double clockNow() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
int64_t second() { return static_cast<int64_t>(clockNow()) + 1; }

void tell(const std::string& line) {
    std::lock_guard<std::mutex> l(mouth);
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

std::atomic<bool> leaving{false};

// Whoever gets here first decides how it ends, and has the last word.
[[noreturn]] void leave(int code, const std::string& why = "") {
    while (leaving.exchange(true)) std::this_thread::sleep_for(std::chrono::seconds(1));
    if (!why.empty()) {
        std::fprintf(stderr, "%s\n", why.c_str());
        tell("{\"do\":\"say\",\"text\":" + quoted(why.substr(0, 200)) + "}");
    }
    std::lock_guard<std::mutex> l(mouth);        // not in the middle of a line. A file being saved is only a .part until it's whole
    std::fflush(stdout);
    std::_Exit(code);
}

// Marks the script as waiting for us, for as long as it does.
struct Waiting {
    Waiting() { busy = 0; }
    ~Waiting() { busy = second(); }
};

// Letters

void put(std::string& s, uint32_t c) {
    if (c < 0x80) s += static_cast<char>(c);
    else if (c < 0x800) { s += static_cast<char>(0xC0 | c >> 6); s += static_cast<char>(0x80 | (c & 63)); }
    else if (c < 0x10000) { s += static_cast<char>(0xE0 | c >> 12); s += static_cast<char>(0x80 | (c >> 6 & 63)); s += static_cast<char>(0x80 | (c & 63)); }
    else { s += static_cast<char>(0xF0 | c >> 18); s += static_cast<char>(0x80 | (c >> 12 & 63)); s += static_cast<char>(0x80 | (c >> 6 & 63)); s += static_cast<char>(0x80 | (c & 63)); }
}

// The next letter, moving `at` past it. False if the bytes there aren't UTF-8: then it's one byte.
bool letter(const std::string& s, size_t& at, uint32_t& c) {
    const auto b = [&](size_t i) { return static_cast<uint32_t>(static_cast<unsigned char>(s[i])); };
    c = b(at);
    if (c < 0x80) { ++at; return true; }
    const size_t more = c >= 0xC2 && c < 0xE0 ? 1 : c >> 4 == 14 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : 0;
    bool good = more && at + more < s.size();
    uint32_t v = c & (0x3Fu >> more);
    for (size_t k = 1; good && k <= more; ++k) { good = (b(at + k) & 0xC0) == 0x80; v = v << 6 | (b(at + k) & 63); }
    if (good && ((more == 2 && (v < 0x800 || (v >= 0xD800 && v < 0xE000))) || (more == 3 && (v < 0x10000 || v > 0x10FFFF)))) good = false;
    if (!good) { ++at; return false; }
    c = v;
    at += more + 1;
    return true;
}

bool isUtf8(const std::string& s) {
    uint32_t c;
    for (size_t at = 0; at < s.size();) if (!letter(s, at, c)) return false;
    return true;
}

bool isSpace(uint32_t c) {
    return c == ' ' || (c >= 9 && c <= 13) || (c >= 0x1C && c <= 0x1F) || c == 0x85 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A)
        || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

std::string trim(const std::string& s) {
    size_t from = s.size(), to = 0;
    uint32_t c;
    for (size_t at = 0; at < s.size();) {
        const size_t was = at;
        if (letter(s, at, c) && isSpace(c)) continue;
        from = std::min(from, was);
        to = at;
    }
    return from < to ? s.substr(from, to - from) : "";
}

std::string fold(const std::string& s) {
    std::string out;
    uint32_t c;
    for (size_t at = 0; at < s.size();) {
        const size_t was = at;
        if (!letter(s, at, c)) { out += s[was]; continue; }
        if (c < 0x80) { out += static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); continue; }
        const auto run = std::partition_point(std::begin(kFolds), std::end(kFolds), [&](const auto& f) { return f.to < c; });
        if (run != std::end(kFolds) && c >= run->from && (c - run->from) % run->step == 0) { put(out, c + static_cast<uint32_t>(run->add)); continue; }
        const auto one = std::partition_point(std::begin(kLongFolds), std::end(kLongFolds), [&](const auto& f) { return f.from < c; });
        if (one != std::end(kLongFolds) && one->from == c) { for (const uint32_t t : one->to) if (t) put(out, t); }
        else put(out, c);
    }
    return out;
}

// As the name of a file or folder on any system, all in small letters.
std::string safe(const std::string& name) {
    std::string s, out;
    for (const char c : fold(trim(name))) s += static_cast<unsigned char>(c) < 32 || std::strchr("<>:\"/\\|?*", c) ? '_' : c;
    uint32_t c;
    for (size_t at = 0; at < s.size();) {
        const size_t was = at;
        const bool good = letter(s, at, c);
        if (out.size() + (at - was) > 180) break;
        if (good) out.append(s, was, at - was); else out += '_';
    }
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
    const std::string stem = out.substr(0, out.find('.'));
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" || (stem.size() == 4 && (!stem.compare(0, 3, "com") || !stem.compare(0, 3, "lpt")) && std::isdigit(static_cast<unsigned char>(stem[3])))) out = "_" + out;
    return out.empty() ? "_" : out;
}

std::string utf16(const std::string& s, bool big, size_t at = 0) {
    std::string out;
    const auto two = [&](size_t i) { const uint32_t a = static_cast<unsigned char>(s[i]), b = static_cast<unsigned char>(s[i + 1]); return big ? a << 8 | b : b << 8 | a; };
    for (; at + 1 < s.size(); at += 2) {
        uint32_t c = two(at);
        if (c >= 0xD800 && c < 0xDC00 && at + 3 < s.size()) {
            const uint32_t d = two(at + 2);
            if (d >= 0xDC00 && d < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00); at += 2; }
        }
        put(out, c >= 0xD800 && c < 0xE000 ? 0xFFFD : c);
    }
    return out;
}

// Text of any of the usual kinds, as UTF-8.
std::string decode(const std::string& s) {
    if (!s.compare(0, 2, "\xFF\xFE")) return utf16(s, false, 2);
    if (!s.compare(0, 2, "\xFE\xFF")) return utf16(s, true, 2);
    if (!s.compare(0, 3, "\xEF\xBB\xBF") && isUtf8(s.substr(3))) return s.substr(3);
    if (isUtf8(s)) return s;
    static const uint16_t odd[] = {0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD,
        0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178};
    std::string out;                             // the old Windows alphabet
    for (const char k : s) { const unsigned char c = static_cast<unsigned char>(k); put(out, c >= 0x80 && c < 0xA0 ? odd[c - 0x80] : c); }
    return out;
}

// Where a script may go

std::string lessEnding(const std::string& path) {
#ifdef _WIN32
    const size_t slash = path.find_last_of("/\\");
#else
    const size_t slash = path.find_last_of('/');
#endif
    const size_t name = slash == std::string::npos ? 0 : slash + 1, dot = path.find_last_of('.');
    return dot == std::string::npos || dot <= name ? path : path.substr(0, dot);
}

// A name inside one of the folders for saved files. Empty if it could lead anywhere else.
fs::path inside(const fs::path& where, const std::string& name) {
    if (where.empty() || name.empty() || name.size() > 1000 || name.back() == '/') return {};
    fs::path p = where;
    std::istringstream in(name);
    for (std::string part; std::getline(in, part, '/');) {
        if (part.empty() || part.back() == '.' || part.back() == ' ') return {};
        for (const char c : part) if (static_cast<unsigned char>(c) < 32 || std::strchr("<>:\"\\|?*", c)) return {};
        p /= fs::u8path(part);
    }
    return p;
}

bool isWord(const std::string& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isalnum(c) || c == '-' || c == '_'; });
}

bool readFile(const fs::path& p, std::string& out, uint64_t from = 0, size_t count = kPiece) {
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) return false;
    std::ifstream in(p, std::ios::binary);
    if (!in.seekg(static_cast<std::streamoff>(from))) return false;
    char b[65536];
    while (out.size() < count && in) {
        in.read(b, static_cast<std::streamsize>(std::min(sizeof b, count - out.size())));
        out.append(b, static_cast<size_t>(in.gcount()));
    }
    return true;
}

// Between Lua and JSON

std::string text(lua_State* L, int at) { size_t n; const char* s = luaL_checklstring(L, at, &n); return {s, n}; }
int give(lua_State* L, const std::string& s) { lua_pushlstring(L, s.data(), s.size()); return 1; }

void push(lua_State* L, const Json& j) {
    luaL_checkstack(L, 4, nullptr);
    switch (j.kind) {
    case Json::Null: lua_pushnil(L); break;
    case Json::Bool: lua_pushboolean(L, j.yes); break;
    case Json::Text: give(L, j.text); break;
    case Json::Number:
        if (j.number == std::floor(j.number) && std::fabs(j.number) < 9e15) lua_pushinteger(L, static_cast<lua_Integer>(j.number));
        else lua_pushnumber(L, j.number);
        break;
    case Json::List: {
        lua_newtable(L);
        lua_Integer n = 0;
        for (const Json& k : j.list) { push(L, k); lua_rawseti(L, -2, ++n); }
        break;
    }
    case Json::Object:
        lua_newtable(L);
        for (const auto& k : j.things) { give(L, k.first); push(L, k.second); lua_rawset(L, -3); }
        break;
    }
}

void encode(lua_State* L, int at, std::string& out, int deep = 0) {
    if (deep > 30 || out.size() > kPageMost) luaL_error(L, "that's too much to say at once");
    luaL_checkstack(L, 4, nullptr);
    at = lua_absindex(L, at);
    switch (lua_type(L, at)) {
    case LUA_TNIL: out += "null"; return;
    case LUA_TBOOLEAN: out += lua_toboolean(L, at) ? "true" : "false"; return;
    case LUA_TSTRING: { size_t n; const char* s = lua_tolstring(L, at, &n); out += quoted({s, n}); return; }
    case LUA_TNUMBER: {
        char b[40];
        if (lua_isinteger(L, at)) std::snprintf(b, sizeof b, "%lld", static_cast<long long>(lua_tointeger(L, at)));
        else if (std::isfinite(lua_tonumber(L, at))) std::snprintf(b, sizeof b, "%.10g", lua_tonumber(L, at));
        else luaL_error(L, "that isn't a number JSON knows");
        out += b;
        return;
    }
    case LUA_TTABLE: {
        const lua_Unsigned n = lua_rawlen(L, at);
        lua_pushnil(L);
        if (n || !lua_next(L, at)) {             // an empty one is a list
            if (n) lua_pop(L, 1);
            out += '[';
            for (lua_Unsigned i = 1; i <= n; ++i) { if (i > 1) out += ','; lua_rawgeti(L, at, static_cast<lua_Integer>(i)); encode(L, -1, out, deep + 1); lua_pop(L, 1); }
            out += ']';
            return;
        }
        char mark = '{';
        do {
            if (lua_type(L, -2) != LUA_TSTRING) luaL_error(L, "a table needs either names or numbers, not both");
            size_t k; const char* s = lua_tolstring(L, -2, &k);
            out += mark; mark = ',';
            out += quoted({s, k}); out += ':';
            encode(L, -1, out, deep + 1);
            lua_pop(L, 1);
        } while (lua_next(L, at));
        out += '}';
        return;
    }
    default: luaL_error(L, "can't send a %s", luaL_typename(L, at));
    }
}

// What a script can do

int next(lua_State* L) {                         // the next event, or nil after so many seconds
    const double most = lua_isnoneornil(L, 1) ? -1 : std::clamp(luaL_checknumber(L, 1), 0.0, 1e7);
    Json e;
    {
        const Waiting w;
        std::unique_lock<std::mutex> l(m);
        const auto some = [] { return !heard.empty(); };
#ifdef KWOMO_SCRIPT_TEST
        static const bool quick = std::getenv("KWOMO_TEST_QUICK");
        if (quick && most >= 0) {
            if (!some()) { l.unlock(); skipped += most; std::fprintf(stderr, "waited %.3f\n", most); lua_pushnil(L); return 1; }
        } else
#endif
        if (most < 0) news.wait(l, some);
        else if (!news.wait_for(l, std::chrono::duration<double>(most), some)) { lua_pushnil(L); return 1; }
        e = std::move(heard.front());
        heard.pop_front();
    }
    const auto know = [](const Json& j) { const std::string p = j.textOf("path"); if (!p.empty() && p.find("://") == std::string::npos) songs.insert(lessEnding(p)); };
    know(e);
    if (const Json* all = e.get("songs")) for (const Json& s : all->list) know(s);
    push(L, e);
    return 1;
}

int show(lua_State* L) {                         // show(title, lines)
    std::string s = "{\"do\":\"show\",\"title\":" + quoted(luaL_optstring(L, 1, "")) + ",\"lines\":";
    luaL_checktype(L, 2, LUA_TTABLE);
    encode(L, 2, s);
    tell(s + "}");
    return 0;
}

template <int which> int plain(lua_State*) {
    static const char* const words[] = {"hide", "play", "pause", "next", "previous"};
    tell(std::string("{\"do\":\"") + words[which] + "\"}");
    return 0;
}

int say(lua_State* L) { tell("{\"do\":\"say\",\"text\":" + quoted(text(L, 1)) + "}"); return 0; }
template <int which> int numbered(lua_State* L) {
    static const char* const words[] = {"\"seek\",\"at\":", "\"volume\",\"to\":", "\"list\",\"from\":"};
    const double n = which == 2 ? luaL_optnumber(L, 1, 0) : luaL_checknumber(L, 1);
    luaL_argcheck(L, std::isfinite(n), 1, "not a number");
    char b[40];
    std::snprintf(b, sizeof b, "%.10g", n);
    tell(std::string("{\"do\":") + words[which] + b + "}");
    return 0;
}

int readBeside(lua_State* L) {                   // read(path, from, count): a song, or a file with the same name beside it
    const std::string path = text(L, 1);
    const lua_Integer from = luaL_optinteger(L, 2, 0), count = luaL_optinteger(L, 3, static_cast<lua_Integer>(kPageMost));
    if (path.find('\0') != std::string::npos || !songs.count(lessEnding(path))) return luaL_error(L, "a script can only read the songs it's told about, and files with the same name beside them");
    std::string s;
    if (from < 0 || count < 0 || !readFile(fs::u8path(path), s, static_cast<uint64_t>(from), std::min(static_cast<size_t>(count), kPiece))) { lua_pushnil(L); return 1; }
    return give(L, s);
}

fs::path saved(lua_State* L, bool mine) {
    const std::string name = text(L, 1);
    fs::path where = files;
    if (!mine && !lua_isnoneornil(L, 2)) {
        const std::string other = text(L, 2);
        if (!reads.count(other)) luaL_error(L, "module.txt doesn't say it reads what %s saved", other.c_str());
        where = files.empty() ? files : files.parent_path() / fs::u8path(other);
    }
    const fs::path p = inside(where, name);
    if (p.empty() && !where.empty()) luaL_error(L, "%s isn't a name for a saved file. safe() makes one", name.c_str());
    return p;
}

int load(lua_State* L) {                         // load(name) or load(name, module)
    const fs::path p = saved(L, false);
    std::string s;
    if (p.empty() || !readFile(p, s)) { lua_pushnil(L); return 1; }
    return give(L, s);
}

int has(lua_State* L) {
    const fs::path p = saved(L, false);
    std::error_code ec;
    lua_pushboolean(L, !p.empty() && fs::is_regular_file(p, ec));
    return 1;
}

int save(lua_State* L, bool more) {
    const fs::path p = saved(L, true);
    const std::string s = text(L, 2);
    if (s.size() > kPiece) return luaL_error(L, "that's too much to save at once");
    std::error_code ec;
    if (!p.empty()) fs::create_directories(p.parent_path(), ec);
    fs::path part = p;
    if (!more) part += ".part";
    bool good = !p.empty();
    if (good) {
        std::ofstream out(part, std::ios::binary | (more ? std::ios::app : std::ios::trunc));
        out << s;
        out.flush();
        good = static_cast<bool>(out);
    }
    if (good && !more) { fs::rename(part, p, ec); good = !ec; }
    if (!good && !more && !p.empty()) fs::remove(part, ec);
    lua_pushboolean(L, good);
    return 1;
}
int saveAll(lua_State* L) { return save(L, false); }
int append(lua_State* L) { return save(L, true); }

int get(lua_State* L) {                          // get(address, {name = value}): status, body, seconds to stay away. Or nil and why
    const std::string address = text(L, 1);
    const size_t slash = address.compare(0, 8, "https://") ? std::string::npos : address.find('/', 8);
    const std::string host = slash == std::string::npos ? "" : address.substr(8, slash - 8);
    if (host.empty()) return luaL_error(L, "an address looks like https://example.org/page");
    if (!reaches.count(host)) return luaL_error(L, "module.txt doesn't say it reaches %s", host.c_str());
    std::string rest = address.substr(slash);
    for (const char c : rest) if (static_cast<unsigned char>(c) <= 32 || static_cast<unsigned char>(c) >= 127 || c == '#') return luaL_error(L, "that address has a letter in it that doesn't belong");
    if (!lua_isnoneornil(L, 2)) {
        luaL_checktype(L, 2, LUA_TTABLE);
        const auto web = [](const std::string& s) {
            static const char* digits = "0123456789ABCDEF";
            std::string out;
            for (const char k : s) {
                const unsigned char c = static_cast<unsigned char>(k);
                if (c < 128 && (std::isalnum(c) || std::strchr("-._~", c))) out += k; else { out += '%'; out += digits[c >> 4]; out += digits[c & 15]; }
            }
            return out;
        };
        char mark = rest.find('?') == std::string::npos ? '?' : '&';
        for (lua_pushnil(L); lua_next(L, 2); lua_pop(L, 1)) {
            if (lua_type(L, -2) != LUA_TSTRING || !(lua_isstring(L, -1))) return luaL_error(L, "get() takes names and values");
            const std::string name = lua_tostring(L, -2);
            lua_pushvalue(L, -1);                // so a number isn't turned into text under lua_next's nose
            rest += mark + web(name) + '=' + web(lua_tostring(L, -1));
            lua_pop(L, 1);
            mark = '&';
        }
    }
    Page p;
    { const Waiting w; p = getPage(host, rest, agent, kPageMost); }
    if (!p.status) { lua_pushnil(L); give(L, p.why); return 2; }
    lua_pushinteger(L, p.status);
    give(L, p.body);
    if (p.wait > 0) lua_pushnumber(L, p.wait); else lua_pushnil(L);
    return 3;
}

int fromJson(lua_State* L) { Json j; if (readJson(text(L, 1), j)) push(L, j); else lua_pushnil(L); return 1; }
int toJson(lua_State* L) { luaL_checkany(L, 1); std::string s; encode(L, 1, s); return give(L, s); }
int foldText(lua_State* L) { return give(L, fold(text(L, 1))); }
int trimText(lua_State* L) { return give(L, trim(text(L, 1))); }
int safeName(lua_State* L) { return give(L, safe(text(L, 1))); }
int decodeText(lua_State* L) {
    const std::string s = text(L, 1), kind = luaL_optstring(L, 2, "");
    luaL_argcheck(L, kind.empty() || kind == "utf-16le" || kind == "utf-16be", 2, "utf-16le, utf-16be or nothing");
    return give(L, kind.empty() ? decode(s) : utf16(s, kind == "utf-16be"));
}
int clockTime(lua_State* L) { lua_pushnumber(L, clockNow() + skipped); return 1; }
int dateTime(lua_State* L) { lua_pushinteger(L, static_cast<lua_Integer>(std::time(nullptr)) + static_cast<lua_Integer>(skipped)); return 1; }

#ifdef KWOMO_SCRIPT_TEST
int escape(lua_State* L) {                       // what a script could do had it broken out of Lua
    const std::string what = text(L, 1), where = text(L, 2);
    std::error_code ec;
    bool did = what == "fenced" && fenced;
    if (what == "write") did = static_cast<bool>(std::ofstream(fs::u8path(where), std::ios::app) << "x" << std::flush);
    if (what == "delete") did = fs::remove(fs::u8path(where), ec);
    if (what == "run") did = std::system(where.c_str()) == 0;
    lua_pushboolean(L, did);
    return 1;
}
#endif

int print(lua_State* L) {                        // to the terminal kWomo was started from
    std::string s;
    for (int i = 1; i <= lua_gettop(L); ++i) { size_t n; const char* t = luaL_tolstring(L, i, &n); s += (i > 1 ? "\t" : "") + std::string(t, n); lua_pop(L, 1); }
    std::fprintf(stderr, "%s\n", s.c_str());
    return 0;
}

// Text only. Lua can also load its own compiled form, which it doesn't check, and a crafted one can do anything.
void run(lua_State* L, const fs::path& p, const std::string& name) {
    std::string s;
    if (!readFile(p, s)) luaL_error(L, "can't read %s", name.c_str());
    if (luaL_loadbufferx(L, s.data(), s.size(), ("@" + name).c_str(), "t") != LUA_OK) lua_error(L);
}

int require(lua_State* L) {                      // require "file", or "module:file" for one of another module's
    const std::string name = text(L, 1);
    luaL_getsubtable(L, LUA_REGISTRYINDEX, "kwomo.files");
    if (lua_getfield(L, -1, name.c_str()) != LUA_TNIL) return 1;
    lua_pop(L, 1);
    const size_t colon = name.find(':');
    const std::string file = name.substr(colon == std::string::npos ? 0 : colon + 1), other = colon == std::string::npos ? "" : name.substr(0, colon);
    if (!isWord(file) || (colon != std::string::npos && !isWord(other))) return luaL_error(L, "require \"file\" or \"module:file\"");
    if (!other.empty() && !fs::exists(folder.parent_path() / other)) return luaL_error(L, "it needs the module %s beside it", other.c_str());
    run(L, (other.empty() ? folder : folder.parent_path() / other) / (file + ".lua"), file + ".lua");
    lua_call(L, 0, 1);
    if (lua_isnil(L, -1)) { lua_pop(L, 1); lua_pushboolean(L, 1); }
    lua_pushvalue(L, -1);
    lua_setfield(L, -3, name.c_str());
    return 1;
}

// Every call to us shows it isn't stuck.
template <lua_CFunction f> int alive(lua_State* L) {
    busy = second();
    std::string why;
    try { return f(L); }
    catch (const std::exception& e) { why = e.what(); }       // a name Windows can't have, say. Lua's own errors pass through
    return luaL_error(L, "%s", why.c_str());
}

int setUp(lua_State* L) {
    for (const luaL_Reg& r : {luaL_Reg{"_G", luaopen_base}, {"string", luaopen_string}, {"table", luaopen_table}, {"math", luaopen_math}, {"utf8", luaopen_utf8}, {"coroutine", luaopen_coroutine}}) {
        luaL_requiref(L, r.name, r.func, 1);
        lua_pop(L, 1);
    }
    for (const char* gone : {"load", "loadfile", "dofile", "collectgarbage"}) { lua_pushnil(L); lua_setglobal(L, gone); }
    lua_getglobal(L, "string"); lua_pushnil(L); lua_setfield(L, -2, "dump"); lua_pop(L, 1);
    static const luaL_Reg all[] = {
        {"next", alive<next>}, {"show", alive<show>}, {"hide", alive<plain<0>>}, {"say", alive<say>},
        {"play", alive<plain<1>>}, {"pause", alive<plain<2>>}, {"skip", alive<plain<3>>}, {"back", alive<plain<4>>},
        {"seek", alive<numbered<0>>}, {"volume", alive<numbered<1>>}, {"list", alive<numbered<2>>},
        {"read", alive<readBeside>}, {"load", alive<load>}, {"has", alive<has>}, {"save", alive<saveAll>}, {"append", alive<append>}, {"get", alive<get>},
        {"json", alive<fromJson>}, {"encode", alive<toJson>}, {"fold", alive<foldText>}, {"trim", alive<trimText>}, {"safe", alive<safeName>}, {"text", alive<decodeText>},
        {"clock", alive<clockTime>}, {"time", alive<dateTime>},
#ifdef KWOMO_SCRIPT_TEST
        {"escape", alive<escape>},
#endif
        {nullptr, nullptr}};
    luaL_newlib(L, all);
    lua_setglobal(L, "kwomo");
    lua_pushcfunction(L, alive<print>); lua_setglobal(L, "print");
    lua_pushcfunction(L, alive<require>); lua_setglobal(L, "require");
    return 0;
}

int runMain(lua_State* L) {
    const std::string file = text(L, 1);
    run(L, folder / fs::u8path(file), file);
    lua_call(L, 0, 0);
    return 0;
}

void* memory(void*, void* p, size_t was, size_t want) {
    static size_t used = 0;
    if (!p) was = 0;                             // then it says what it's for, not a size
    if (!want) { std::free(p); used -= was; return nullptr; }
    if (want > was && used + (want - was) > kMost) return nullptr;
    void* const now = std::realloc(p, want);
    if (now) used += want - was;
    return now;
}

bool readLine(std::string& line) {               // of any length kWomo would send
    while (std::getline(std::cin, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty()) return true;
    }
    return false;
}

int start(const std::vector<std::string>& args) {
    if (args.size() < 3) { std::fputs("kWomo uses this to run modules written in Lua.\n", stderr); return 2; }
    folder = fs::u8path(args[1]);
    for (size_t i = 3; i + 1 < args.size(); i += 2) {
        std::istringstream words(args[i + 1]);
        for (std::string w; words >> w;) (args[i] == "--reaches" ? reaches : reads).insert(w);
    }
    for (auto it = reads.begin(); it != reads.end();) it = isWord(*it) ? std::next(it) : reads.erase(it);
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    std::ios::sync_with_stdio(false);
    // kWomo says hello first, and with it where to save.
    std::string line;
    Json hello;
    if (!readLine(line) || !readJson(line, hello) || hello.textOf("event") != "hello") return 2;
    if (!hello.textOf("files").empty()) files = fs::u8path(hello.textOf("files"));
    agent = "kWomo/" + hello.textOf("kwomo") + " (https://github.com/utp-products/kwomo)";
    heard.push_back(std::move(hello));
    fenced = fence(files.u8string(), !reaches.empty());   // before there are other threads, which it wouldn't hold

    std::thread([] {
        std::string s;
        while (readLine(s)) {
            Json j;
            if (!readJson(s, j)) continue;
            { std::lock_guard<std::mutex> l(m); heard.push_back(std::move(j)); }
            news.notify_one();
        }
        leave(0);                                // kWomo has closed, or turned it off
    }).detach();
    std::thread([] {
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            const int64_t since = busy;
            if (since && second() - since > kStuck) leave(3, "It got stuck");
        }
    }).detach();

    lua_State* L = lua_newstate(memory, nullptr, luaL_makeseed(nullptr));
    if (!L) return 1;
    lua_pushcfunction(L, setUp);
    int went = lua_pcall(L, 0, 0, 0);
    if (went == LUA_OK) {
        busy = second();
        lua_pushcfunction(L, runMain);
        give(L, args[2]);
        went = lua_pcall(L, 1, 0, 0);
    }
    busy = 0;
    if (went != LUA_OK) {
        const char* why = lua_tostring(L, -1);
        leave(1, why ? why : "It stopped");
    }
    leave(0);
}

} // namespace

#ifdef _WIN32
int main() {                                     // Windows gives main() its words in some old alphabet, so ask again
    int n = 0;
    wchar_t** w = CommandLineToArgvW(GetCommandLineW(), &n);
    std::vector<std::string> args;
    for (int i = 0; w && i < n; ++i) args.push_back(fs::path(w[i]).u8string());
    return start(args);
}
#else
int main(int argc, char** argv) { return start({argv, argv + argc}); }
#endif
