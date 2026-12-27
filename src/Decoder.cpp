#include "Decoder.h"

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_stdinc.h>

#include "File.h"
#include "Modules.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>

#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#include "dr_flac.h"
#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "dr_mp3.h"
#define DR_WAV_IMPLEMENTATION
#define DR_WAV_NO_STDIO
#include "dr_wav.h"

namespace fs = std::filesystem;

namespace kwomo {
namespace {

template <class Origin> int whence(Origin o) { return o == 0 ? SEEK_SET : o == 1 ? SEEK_CUR : SEEK_END; }

// Where the file really begins, after any ID3 tags stuck on the front. Leaves the file there.
int64_t afterTags(File& f) {
    int64_t at = 0;
    unsigned char h[10];
    while (f.seek(at) && f.read(h, sizeof h) == sizeof h && !std::memcmp(h, "ID3", 3))
        at += 10 + ((h[6] & 127) << 21 | (h[7] & 127) << 14 | (h[8] & 127) << 7 | (h[9] & 127)) + (h[5] & 0x10 ? 10 : 0);
    f.seek(at);
    return at;
}

class Base : public Decoder {
public:
    const Format& format() const override { return format_; }
protected:
    File file_;
    Format format_;
};

class Mp3 : public Base {
public:
    ~Mp3() override { if (ok_) drmp3_uninit(&d_); }
    bool open(const std::string& path) {
        if (!file_.open(path)) return false;
        ok_ = drmp3_init(&d_,
            [](void* u, void* out, size_t n) { return static_cast<File*>(u)->read(out, n); },
            [](void* u, int o, drmp3_seek_origin w) -> drmp3_bool32 { return static_cast<File*>(u)->seek(o, whence(w)); },
            [](void* u, drmp3_int64* c) -> drmp3_bool32 { *c = static_cast<File*>(u)->tell(); return *c >= 0; },
            nullptr, &file_, nullptr);
        if (!ok_) return false;
        format_ = {"MP3", static_cast<int>(d_.sampleRate), static_cast<int>(d_.channels), 0, 0};
        format_.frames = drmp3_get_pcm_frame_count(&d_);     // from the header, or by counting if there isn't one
        return true;
    }
    uint64_t read(float* out, uint64_t frames) override { return drmp3_read_pcm_frames_f32(&d_, frames, out); }
    int kbps() const override { return d_.decoder.header[0] ? static_cast<int>(drmp3_hdr_bitrate_kbps(d_.decoder.header)) : 0; }
    bool seek(uint64_t frame) override {
        if (frame && !indexed_) index();
        return drmp3_seek_to_pcm_frame(&d_, frame);
    }
private:
    // MP3 has no index, and without one a jump decodes everything before it. dr_mp3 can build one but unpacks the whole
    // file to do it, so hop from frame header to frame header instead: about a hundred times quicker.
    void index() {
        indexed_ = true;
        const int64_t back = file_.tell();
        struct Hop { uint64_t pos, pcm; };
        std::vector<Hop> last;                   // the frames leading up to this one, which the decoder needs first
        std::vector<unsigned char> buf(1 << 18);
        uint64_t pos = d_.streamStartOffset, pcm = 0, at = 0, next = 0;
        size_t have = 0;
        const auto need = [&](uint64_t p, size_t n) {
            if (p >= at && p + n <= at + have) return true;
            if (!file_.seek(static_cast<int64_t>(p), SEEK_SET)) return false;
            at = p;
            have = file_.read(buf.data(), buf.size());
            return have >= n;
        };
        const uint64_t apart = static_cast<uint64_t>(d_.sampleRate) * 2;          // a point every two seconds
        while (need(pos, 4)) {
            const unsigned char* h = &buf[pos - at];
            if (!drmp3_hdr_valid(h) || DRMP3_HDR_IS_FREE_FORMAT(h) || drmp3_hdr_sample_rate_hz(h) != d_.sampleRate) break;
            last.push_back({pos, pcm});
            if (last.size() > kLead + 1) last.erase(last.begin());
            if (pcm >= next && last.size() == kLead + 1) {
                points_.push_back({last.front().pos, pcm, static_cast<drmp3_uint16>(kLead), 0});
                next = pcm + apart;
            }
            pcm += drmp3_hdr_frame_samples(h);
            pos += static_cast<uint64_t>(drmp3_hdr_frame_bytes(h, 0) + drmp3_hdr_padding(h));
        }
        file_.seek(back, SEEK_SET);
        // Trust it only if it agrees with the length we already know. If not, the slow way still works.
        const uint64_t want = d_.totalPCMFrameCount != DRMP3_UINT64_MAX ? d_.totalPCMFrameCount : format_.frames + d_.delayInPCMFrames + d_.paddingInPCMFrames;
        if (points_.empty() || (pcm > want ? pcm - want : want - pcm) > 1152 * 2) { points_.clear(); return; }
        drmp3_bind_seek_table(&d_, static_cast<drmp3_uint32>(points_.size()), points_.data());
    }

    static constexpr size_t kLead = 9;           // enough for the longest bit reservoir
    bool indexed_ = false;
    drmp3 d_{};
    std::vector<drmp3_seek_point> points_;
    bool ok_ = false;
};

class Flac : public Base {
public:
    ~Flac() override { if (d_) drflac_close(d_); }
    bool open(const std::string& path) {
        if (!file_.open(path)) return false;
        // dr_flac steps over a tag on the front, then forgets it did and looks for the music in the wrong place. So it gets the
        // file from after the tag, as if that were all there is.
        begins_ = afterTags(file_);
        d_ = drflac_open(
            [](void* u, void* out, size_t n) { return static_cast<Flac*>(u)->file_.read(out, n); },
            [](void* u, int o, drflac_seek_origin w) -> drflac_bool32 {
                Flac& me = *static_cast<Flac*>(u);
                return me.file_.seek(o + (whence(w) == SEEK_SET ? me.begins_ : 0), whence(w));
            },
            [](void* u, drflac_int64* c) -> drflac_bool32 {
                Flac& me = *static_cast<Flac*>(u);
                *c = me.file_.tell() - me.begins_;
                return *c >= 0;
            },
            this, nullptr);
        if (!d_) return false;
        format_ = {"FLAC", static_cast<int>(d_->sampleRate), d_->channels, d_->bitsPerSample, d_->totalPCMFrameCount};
        return true;
    }
    uint64_t read(float* out, uint64_t frames) override {
        const uint64_t n = drflac_read_pcm_frames_f32(d_, frames, out);
        span_ += n;
        if (span_ >= d_->sampleRate) {           // measured over a second of sound
            kbps_ = static_cast<int>((file_.taken - mark_) * 8 * d_->sampleRate / span_ / 1000);
            mark_ = file_.taken;
            span_ = 0;
        }
        return n;
    }
    int kbps() const override { return kbps_; }
    bool seek(uint64_t frame) override {
        const bool ok = drflac_seek_to_pcm_frame(d_, frame);
        mark_ = file_.taken;
        span_ = 0;
        return ok;
    }
private:
    int64_t begins_ = 0;
    uint64_t mark_ = 0, span_ = 0;
    int kbps_ = 0;
    drflac* d_ = nullptr;
};

class Wav : public Base {
public:
    ~Wav() override { if (ok_) drwav_uninit(&d_); }
    bool open(const std::string& path) {
        if (!file_.open(path)) return false;
        ok_ = drwav_init(&d_,
            [](void* u, void* out, size_t n) { return static_cast<File*>(u)->read(out, n); },
            [](void* u, int o, drwav_seek_origin w) -> drwav_bool32 { return static_cast<File*>(u)->seek(o, whence(w)); },
            [](void* u, drwav_int64* c) -> drwav_bool32 { *c = static_cast<File*>(u)->tell(); return *c >= 0; },
            &file_, nullptr);
        if (!ok_) return false;
        format_ = {"WAV", static_cast<int>(d_.sampleRate), d_.channels, d_.bitsPerSample, d_.totalPCMFrameCount};
        return true;
    }
    uint64_t read(float* out, uint64_t frames) override { return drwav_read_pcm_frames_f32(&d_, frames, out); }
    int kbps() const override { return static_cast<int>(d_.fmt.avgBytesPerSec / 125); }
    bool seek(uint64_t frame) override { return drwav_seek_to_pcm_frame(&d_, frame); }
private:
    drwav d_{};
    bool ok_ = false;
};

std::string extension(const std::string& path) {
    std::string e = fs::u8path(path).extension().u8string();
    if (!e.empty()) e.erase(0, 1);
    for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e;
}

// A file a module is playing for us.
class Borrowed : public Decoder {
public:
    Borrowed(const kwomo_decoder* d, void* file, Format f) : d_(d), file_(file), format_(std::move(f)) {}
    ~Borrowed() override { d_->close(file_); }
    const Format& format() const override { return format_; }
    uint64_t read(float* out, uint64_t frames) override { return std::min(frames, d_->read(file_, out, frames)); }
    bool seek(uint64_t frame) override { return d_->seek(file_, frame) != 0; }
    int kbps() const override { return d_->kbps ? d_->kbps(file_) : 0; }
private:
    const kwomo_decoder* d_;
    void* file_;
    Format format_;
};

std::unique_ptr<Decoder> askModules(const std::string& path, std::string& why) {
    for (const Module& m : modules()) {
        if (!m.decoder) continue;
        kwomo_format f{};
        char said[200] = {};
        void* file = m.decoder->open(path.c_str(), &f, said, sizeof said);
        said[sizeof said - 1] = f.name[sizeof f.name - 1] = 0;
        if (!file) { if (said[0]) why = said; continue; }
        auto d = std::make_unique<Borrowed>(m.decoder, file, Format{f.name, f.rate, f.channels, f.bits, f.frames});
        if (f.rate > 0 && f.channels > 0 && f.channels <= 8) return d;
    }
    return nullptr;
}

template <class T> std::unique_ptr<Decoder> attempt(const std::string& path) {
    auto d = std::make_unique<T>();
    if (!d->open(path) || d->format().rate <= 0 || d->format().channels <= 0) return nullptr;
    return d;
}

} // namespace

const std::vector<std::string>& playableExtensions() {
    static const std::vector<std::string> all = [] {
        std::vector<std::string> v{"mp3", "flac", "wav"};
        for (const Module& m : modules()) {
            const std::string s = m.decoder ? m.decoder->extensions : "";
            for (size_t i = 0; i < s.size();) {
                const size_t e = std::min(s.find(';', i), s.size());
                const std::string one = s.substr(i, e - i);
                if (!one.empty() && std::find(v.begin(), v.end(), one) == v.end()) v.push_back(one);
                i = e + 1;
            }
        }
        return v;
    }();
    return all;
}

bool looksPlayable(const std::string& path) {
    const auto& all = playableExtensions();
    return std::find(all.begin(), all.end(), extension(path)) != all.end();
}

std::unique_ptr<Decoder> openDecoder(const std::string& path, std::string& why) {
    // Go by what is in the file, not by its name: plenty of ".mp3" files are something else.
    if (path.find("://") != std::string::npos) { why = "kWomo doesn't play streams"; return nullptr; }
    File probe;
    if (!probe.open(path)) {
        std::error_code ec;
        why = std::filesystem::exists(std::filesystem::u8path(path), ec) ? "can't open the file" : kMissing;
        return nullptr;
    }
    unsigned char head[12] = {};
    const size_t got = probe.read(head, sizeof head);
    unsigned char then[4] = {};                  // some taggers put an ID3 tag on the front of a FLAC file
    const bool flac = afterTags(probe) >= 0 && probe.read(then, sizeof then) == sizeof then && !std::memcmp(then, "fLaC", 4);
    std::unique_ptr<Decoder> d;
    if (flac) {
        d = attempt<Flac>(path);
    } else if (got == 12 && (!std::memcmp(head, "RIFF", 4) || !std::memcmp(head, "RF64", 4)) && !std::memcmp(head + 8, "WAVE", 4)) {
        d = attempt<Wav>(path);
    } else if ((got >= 3 && !std::memcmp(head, "ID3", 3)) || (got >= 2 && head[0] == 0xFF && (head[1] & 0xE0) == 0xE0)
               || extension(path) == "mp3") {
        d = attempt<Mp3>(path);
    } else {
        why = "not a kind of file kWomo plays";
        return askModules(path, why);
    }
    if (!d) {
        why = "the file is damaged";
        std::string theirs;
        d = askModules(path, theirs);            // or has the wrong name
    }
    return d;
}

std::vector<float> decodeClip(const unsigned char* mp3, size_t size, int rate) {
    drmp3_config have{};
    drmp3_uint64 frames = 0;
    float* all = drmp3_open_memory_and_read_pcm_frames_f32(mp3, size, &have, &frames, nullptr);
    std::vector<float> out;
    if (!all) return out;
    const SDL_AudioSpec from{SDL_AUDIO_F32, static_cast<int>(have.channels), static_cast<int>(have.sampleRate)}, to{SDL_AUDIO_F32, 1, rate};
    Uint8* got = nullptr;
    int bytes = 0;
    if (SDL_ConvertAudioSamples(&from, reinterpret_cast<const Uint8*>(all), static_cast<int>(frames * have.channels * sizeof(float)), &to, &got, &bytes))
        out.assign(reinterpret_cast<const float*>(got), reinterpret_cast<const float*>(got) + static_cast<size_t>(bytes) / sizeof(float));
    SDL_free(got);
    drmp3_free(all, nullptr);
    return out;
}

} // namespace kwomo
