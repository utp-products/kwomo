#include "Json.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace kwomo {
namespace {

void put(std::string& s, uint32_t c) {
    if (c < 0x80) s += static_cast<char>(c);
    else if (c < 0x800) { s += static_cast<char>(0xC0 | c >> 6); s += static_cast<char>(0x80 | (c & 63)); }
    else if (c < 0x10000) { s += static_cast<char>(0xE0 | c >> 12); s += static_cast<char>(0x80 | (c >> 6 & 63)); s += static_cast<char>(0x80 | (c & 63)); }
    else { s += static_cast<char>(0xF0 | c >> 18); s += static_cast<char>(0x80 | (c >> 12 & 63)); s += static_cast<char>(0x80 | (c >> 6 & 63)); s += static_cast<char>(0x80 | (c & 63)); }
}

struct Reader {
    const std::string& s;
    size_t at = 0;

    char now() const { return at < s.size() ? s[at] : '\0'; }
    void space() { while (now() == ' ' || now() == '\t' || now() == '\n' || now() == '\r') ++at; }
    bool take(char c) { if (now() != c) return false; ++at; return true; }
    bool word(const char* w) {
        const std::string k = w;
        if (s.compare(at, k.size(), k)) return false;
        at += k.size();
        return true;
    }
    bool four(uint32_t& v) {
        v = 0;
        for (int i = 0; i < 4; ++i, ++at) {
            const char c = now();
            v = v * 16 + static_cast<uint32_t>(c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99);
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
        }
        return true;
    }
    bool text(std::string& out) {
        if (!take('"')) return false;
        while (at < s.size()) {
            const char c = s[at++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 32) return false;
            if (c != '\\') { out += c; continue; }
            const char e = now();
            ++at;
            switch (e) {
            case '"': case '\\': case '/': out += e; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                uint32_t a = 0, b = 0;
                if (!four(a)) return false;
                if (a >= 0xD800 && a < 0xDC00 && s.compare(at, 2, "\\u") == 0) {
                    const size_t back = at;
                    at += 2;
                    if (!four(b)) return false;
                    if (b >= 0xDC00 && b < 0xE000) a = 0x10000 + ((a - 0xD800) << 10) + (b - 0xDC00);
                    else at = back;
                }
                if (a >= 0xDC80 && a < 0xDD00) out += static_cast<char>(a & 0xFF);       // the odd byte quoted() put there
                else put(out, a >= 0xD800 && a < 0xE000 ? 0xFFFD : a);
                break;
            }
            default: return false;
            }
        }
        return false;
    }
    bool digits() { const size_t from = at; while (now() >= '0' && now() <= '9') ++at; return at > from; }
    bool number(double& v) {
        const size_t from = at;
        take('-');
        if (!take('0') && !digits()) return false;
        if (take('.') && !digits()) return false;
        if (now() == 'e' || now() == 'E') { ++at; if (!take('+')) take('-'); if (!digits()) return false; }
        v = std::strtod(s.substr(from, at - from).c_str(), nullptr);
        return std::isfinite(v);
    }
    bool value(Json& j, int deep) {
        if (deep > 32) return false;
        space();
        switch (now()) {
        case '"': j.kind = Json::Text; return text(j.text);
        case 't': j.kind = Json::Bool; j.yes = true; return word("true");
        case 'f': j.kind = Json::Bool; return word("false");
        case 'n': return word("null");
        case '[':
            ++at;
            j.kind = Json::List;
            space();
            if (take(']')) return true;
            do { j.list.emplace_back(); if (!value(j.list.back(), deep + 1)) return false; space(); } while (take(','));
            return take(']');
        case '{':
            ++at;
            j.kind = Json::Object;
            space();
            if (take('}')) return true;
            do {
                j.things.emplace_back();
                space();
                if (!text(j.things.back().first)) return false;
                space();
                if (!take(':') || !value(j.things.back().second, deep + 1)) return false;
                space();
            } while (take(','));
            return take('}');
        default: j.kind = Json::Number; return number(j.number);
        }
    }
};

} // namespace

bool readJson(const std::string& s, Json& out) {
    out = {};
    Reader r{s};
    if (!r.value(out, 0)) return false;
    r.space();
    return r.at == s.size();
}

std::string quoted(const std::string& s) {
    std::string out = "\"";
    char b[8];
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            if (c == '"' || c == '\\') { out += '\\'; out += s[i]; }
            else if (c < 32 || c == 127) { std::snprintf(b, sizeof b, "\\u%04x", c); out += b; }
            else out += s[i];
            ++i;
            continue;
        }
        const size_t more = c >= 0xC2 && c < 0xE0 ? 1 : (c >> 4) == 14 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : 0;
        bool good = more && i + more < s.size();
        for (size_t k = 1; good && k <= more; ++k) good = (static_cast<unsigned char>(s[i + k]) & 0xC0) == 0x80;
        const unsigned char d = good ? static_cast<unsigned char>(s[i + 1]) : 0;
        if ((c == 0xE0 && d < 0xA0) || (c == 0xED && d > 0x9F) || (c == 0xF0 && d < 0x90) || (c == 0xF4 && d > 0x8F)) good = false;
        if (good) { out.append(s, i, more + 1); i += more + 1; }
        else { std::snprintf(b, sizeof b, "\\udc%02x", c); out += b; ++i; }
    }
    return out + '"';
}

} // namespace kwomo
