#include "Decoder.h"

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

// The one place that touches the disk.
struct File {
    std::FILE* f = nullptr;
    uint64_t taken = 0;

    ~File() { if (f) std::fclose(f); }
    bool open(const std::string& path) {
#ifdef _WIN32
        f = _wfopen(fs::u8path(path).c_str(), L"rb");
#else
        f = std::fopen(path.c_str(), "rb");
#endif
        return f != nullptr;
    }
    size_t read(void* out, size_t n) { n = std::fread(out, 1, n, f); taken += n; return n; }
    bool seek(int64_t offset, int whence) {
#ifdef _WIN32
        return _fseeki64(f, offset, whence) == 0;
#else
        return fseeko(f, static_cast<off_t>(offset), whence) == 0;
#endif
    }
    int64_t tell() {
#ifdef _WIN32
        return _ftelli64(f);
#else
        return static_cast<int64_t>(ftello(f));
#endif
    }
};

template <class Origin> int whence(Origin o) { return o == 0 ? SEEK_SET : o == 1 ? SEEK_CUR : SEEK_END; }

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
        d_ = drflac_open(
            [](void* u, void* out, size_t n) { return static_cast<File*>(u)->read(out, n); },
            [](void* u, int o, drflac_seek_origin w) -> drflac_bool32 { return static_cast<File*>(u)->seek(o, whence(w)); },
            [](void* u, drflac_int64* c) -> drflac_bool32 { *c = static_cast<File*>(u)->tell(); return *c >= 0; },
            &file_, nullptr);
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

template <class T> std::unique_ptr<Decoder> attempt(const std::string& path) {
    auto d = std::make_unique<T>();
    if (!d->open(path) || d->format().rate <= 0 || d->format().channels <= 0) return nullptr;
    return d;
}

} // namespace

const std::vector<std::string>& playableExtensions() {
    static const std::vector<std::string> all{"mp3", "flac", "wav"};
    return all;
}

bool looksPlayable(const std::string& path) {
    const auto& all = playableExtensions();
    return std::find(all.begin(), all.end(), extension(path)) != all.end();
}

std::unique_ptr<Decoder> openDecoder(const std::string& path, std::string& why) {
    // Go by what is in the file, not by its name: plenty of ".mp3" files are something else.
    File probe;
    if (!probe.open(path)) { why = "can't open the file"; return nullptr; }
    unsigned char head[12] = {};
    const size_t got = probe.read(head, sizeof head);
    std::unique_ptr<Decoder> d;
    if (got >= 4 && !std::memcmp(head, "fLaC", 4)) {
        d = attempt<Flac>(path);
    } else if (got == 12 && (!std::memcmp(head, "RIFF", 4) || !std::memcmp(head, "RF64", 4)) && !std::memcmp(head + 8, "WAVE", 4)) {
        d = attempt<Wav>(path);
    } else if ((got >= 3 && !std::memcmp(head, "ID3", 3)) || (got >= 2 && head[0] == 0xFF && (head[1] & 0xE0) == 0xE0)
               || extension(path) == "mp3") {
        d = attempt<Mp3>(path);
        if (!d) d = attempt<Flac>(path);      // FLAC with an ID3 tag stuck on the front
    } else {
        why = "not a kind of file kWomo plays";
        return nullptr;
    }
    if (!d) why = "the file is damaged";
    return d;
}

} // namespace kwomo
