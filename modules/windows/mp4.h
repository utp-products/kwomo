// How much of an MP4's sound is the song. Encoders put a run-up before it and padding after, and Windows plays both.
// Plain C++, so it's tested everywhere.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

struct Mp4Trim {
    bool known = false, fromComment = false;
    int timescale = 0;                  // of the sound's track, for the numbers from its edit list
    int64_t before = 0, length = 0;     // frames to skip, and frames of song
};

namespace mp4 {

inline uint64_t number(const unsigned char* p, int bytes) {
    uint64_t v = 0;
    for (int i = 0; i < bytes; ++i) v = v << 8 | p[i];
    return v;
}

struct Box { const unsigned char* data; size_t size; };

// The boxes of one name directly inside `in`.
inline std::vector<Box> all(Box in, const char* name) {
    std::vector<Box> out;
    for (size_t at = 0; at + 8 <= in.size;) {
        uint64_t size = number(in.data + at, 4), head = 8;
        if (size == 1 && at + 16 <= in.size) { size = number(in.data + at + 8, 8); head = 16; }
        else if (size == 0) size = in.size - at;
        if (size < head || size > in.size - at) break;
        if (!std::memcmp(in.data + at + 4, name, 4)) out.push_back({in.data + at + head, static_cast<size_t>(size - head)});
        at += static_cast<size_t>(size);
    }
    return out;
}

inline Box one(Box in, const char* name) {
    const auto found = all(in, name);
    return found.empty() ? Box{nullptr, 0} : found.front();
}

// What's in the moov box, wherever it is in the file. Empty if there's none, or it's unbelievably big.
inline std::vector<unsigned char> moov(std::FILE* f) {
    unsigned char head[16];
    for (int boxes = 0; boxes < 1000; ++boxes) {
        if (std::fread(head, 1, 8, f) != 8) break;
        uint64_t size = number(head, 4), used = 8;
        if (size == 1) { if (std::fread(head + 8, 1, 8, f) != 8) break; size = number(head + 8, 8); used = 16; }
        if (size < used) break;
        const uint64_t rest = size - used;
        if (!std::memcmp(head + 4, "moov", 4)) {
            if (rest > 64u << 20) break;
            std::vector<unsigned char> data(static_cast<size_t>(rest));
            if (std::fread(data.data(), 1, data.size(), f) != data.size()) break;
            return data;
        }
        for (uint64_t left = rest; left;) {          // fseek takes a long, which is 32 bits on Windows
            const long step = left > 0x40000000 ? 0x40000000 : static_cast<long>(left);
            if (std::fseek(f, step, SEEK_CUR)) return {};
            left -= static_cast<uint64_t>(step);
        }
    }
    return {};
}

} // namespace mp4

// iTunes' comment wins, since it says exactly; otherwise the edit list of the first sound track.
inline Mp4Trim readMp4Trim(std::FILE* f) {
    using namespace mp4;
    Mp4Trim t;
    const std::vector<unsigned char> data = moov(f);
    const Box movie{data.data(), data.size()};
    const Box mvhd = one(movie, "mvhd");
    const int64_t movieScale = mvhd.size >= 24 ? static_cast<int64_t>(number(mvhd.data + (mvhd.data[0] == 1 ? 20 : 12), 4)) : 0;
    Box track{nullptr, 0};
    for (const Box& trak : all(movie, "trak")) {
        const Box hdlr = one(one(trak, "mdia"), "hdlr");
        if (hdlr.size >= 12 && !std::memcmp(hdlr.data + 8, "soun", 4)) { track = trak; break; }
    }
    const Box mdhd = one(one(track, "mdia"), "mdhd");
    if (mdhd.size >= 24) t.timescale = static_cast<int>(number(mdhd.data + (mdhd.data[0] == 1 ? 20 : 12), 4));

    Box meta = one(one(movie, "udta"), "meta");
    if (meta.size >= 4) { meta.data += 4; meta.size -= 4; }           // it starts with a version
    for (const Box& item : all(one(meta, "ilst"), "----")) {
        const Box name = one(item, "name"), value = one(item, "data");
        if (name.size != 12 || std::memcmp(name.data + 4, "iTunSMPB", 8) || value.size <= 8) continue;
        const std::string text(reinterpret_cast<const char*>(value.data) + 8, value.size - 8);
        unsigned before = 0, after = 0;
        unsigned long long real = 0;
        if (std::sscanf(text.c_str(), " %*x %x %x %llx", &before, &after, &real) == 3 && real > 0 && real < 1ull << 40) {
            t.known = t.fromComment = true;
            t.before = before;
            t.length = static_cast<int64_t>(real);
            return t;
        }
    }

    const Box elst = one(one(track, "edts"), "elst");
    if (elst.size < 8 || t.timescale <= 0 || movieScale <= 0) return t;
    const int wide = elst.data[0] == 1 ? 8 : 4;
    const size_t entry = static_cast<size_t>(wide) * 2 + 4;
    // One edit is the ordinary case. More than one is real editing, which is left alone.
    if (number(elst.data + 4, 4) != 1 || elst.size < 8 + entry) return t;
    const int64_t lasts = static_cast<int64_t>(number(elst.data + 8, wide));
    const uint64_t raw = number(elst.data + 8 + wide, wide);
    const int64_t starts = wide == 4 ? static_cast<int32_t>(raw) : static_cast<int64_t>(raw);
    if (starts < 0 || lasts <= 0 || lasts > (1ll << 40)) return t;
    t.known = true;
    t.before = starts;
    t.length = (lasts * t.timescale + movieScale / 2) / movieScale;
    return t;
}
