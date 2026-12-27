#pragma once
// Turns one file into sound. Every decoder hands back interleaved floats at the file's own rate.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace kwomo {

struct Format {
    std::string name;          // "FLAC"
    int rate = 0;              // Hz
    int channels = 0;
    int bits = 0;              // 0 where it means nothing, as in MP3
    uint64_t frames = 0;       // 0 if unknown
};

class Decoder {
public:
    virtual ~Decoder() = default;
    virtual const Format& format() const = 0;
    // Fills up to `frames` frames. Returns how many; 0 is the end.
    virtual uint64_t read(float* out, uint64_t frames) = 0;
    virtual bool seek(uint64_t frame) = 0;
    // Bitrate right now, in kbit/s. It moves in files that vary it.
    virtual int kbps() const = 0;
};

// What `why` says when there is no such file.
inline constexpr char kMissing[] = "the file isn't there";

// nullptr, with a plain reason in `why`, if the file can't be played.
std::unique_ptr<Decoder> openDecoder(const std::string& path, std::string& why);

// A short MP3 that is already in memory, as one channel at this rate. Empty if it can't be read.
std::vector<float> decodeClip(const unsigned char* mp3, size_t size, int rate);

// Extensions we play, lower case, no dot.
const std::vector<std::string>& playableExtensions();
bool looksPlayable(const std::string& path);

} // namespace kwomo
