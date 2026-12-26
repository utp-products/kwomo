// Plays what kWomo doesn't by borrowing the FFmpeg already on the computer: AAC and Apple Lossless in M4A, Ogg Vorbis,
// Opus, WMA and more. Nothing of FFmpeg is included here, only called.

#include "../../include/kwomo_module.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/log.h>
}

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

// Only kinds that hold their own sound. FFmpeg also reads lists that point at other files and the web, which have no
// business being opened by a music player.
constexpr char kKinds[] = "mov,mp4,m4a,3gp,3g2,mj2,ogg,asf,aac,ape,wv,mpc,mpc8,tta,tak,aiff,au,caf,w64,dsf,matroska,webm,mp3,ac3,eac3,dts,amr,oma";
constexpr char kExtensions[] = "m4a;m4b;aac;ogg;oga;opus;wma;ape;wv;mpc;tta;aif;aiff;caf";

struct Closer {
    void operator()(AVFormatContext* p) const { avformat_close_input(&p); }
    void operator()(AVCodecContext* p) const { avcodec_free_context(&p); }
    void operator()(AVPacket* p) const { av_packet_free(&p); }
    void operator()(AVFrame* p) const { av_frame_free(&p); }
};
template <class T> using Own = std::unique_ptr<T, Closer>;

int channelsOf(const AVFrame* f) {
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 24, 100)
    return f->ch_layout.nb_channels;
#else
    return f->channels;
#endif
}

Own<AVFormatContext> openFile(const char* path) {
    AVFormatContext* f = nullptr;
    AVDictionary* o = nullptr;
    av_dict_set(&o, "format_whitelist", kKinds, 0);
    av_dict_set(&o, "protocol_whitelist", "file", 0);
    const int r = avformat_open_input(&f, (std::string("file:") + path).c_str(), nullptr, &o);
    av_dict_free(&o);
    return Own<AVFormatContext>(r < 0 ? nullptr : f);
}

class File {
public:
    const char* open(const char* path) {         // what went wrong, or nullptr
        file_ = openFile(path);
        if (!file_) return "not a kind of file kWomo plays";
        if (avformat_find_stream_info(file_.get(), nullptr) < 0) return "the file is damaged";
        const int i = av_find_best_stream(file_.get(), AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
        if (i < 0) return "there's no sound in it that FFmpeg can play";
        for (unsigned k = 0; k < file_->nb_streams; ++k) file_->streams[k]->discard = static_cast<int>(k) == i ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
        stream_ = file_->streams[i];
        const AVCodec* c = avcodec_find_decoder(stream_->codecpar->codec_id);
        if (!c) return "FFmpeg here can't play this kind of sound";
        codec_.reset(avcodec_alloc_context3(c));
        packet_.reset(av_packet_alloc());
        frame_.reset(av_frame_alloc());
        if (!codec_ || !packet_ || !frame_ || avcodec_parameters_to_context(codec_.get(), stream_->codecpar) < 0) return "there isn't enough memory";
        codec_->pkt_timebase = stream_->time_base;
        codec_->request_sample_fmt = AV_SAMPLE_FMT_FLT;
        codec_->thread_count = 1;
        if (avcodec_open2(codec_.get(), c, nullptr) < 0) return "FFmpeg here can't play this kind of sound";
        // The first piece settles the rate and channels, which the file's own header can get wrong.
        if (!next()) return "the file is damaged";
        rate_ = frame_->sample_rate;
        channels_ = channelsOf(frame_.get());
        if (rate_ <= 0 || channels_ < 1 || channels_ > 8) return "its sound format isn't supported";
        origin_ = frame_->best_effort_timestamp == AV_NOPTS_VALUE ? 0 : frame_->best_effort_timestamp;
        at_ = 0;
        measure();
        take();
        return nullptr;
    }

    void describe(kwomo_format& f) const {
        const AVCodecParameters* p = stream_->codecpar;
        const char* name = avcodec_get_name(p->codec_id);
        static const struct { const char *is, *say; } names[] = {{"vorbis", "OGG"}, {"wmav1", "WMA"}, {"wmav2", "WMA"}, {"wmapro", "WMA"},
            {"wmalossless", "WMA"}, {"wavpack", "WV"}, {"musepack7", "MPC"}, {"musepack8", "MPC"}, {"mp3float", "MP3"}};
        for (const auto& n : names) if (!std::strcmp(name, n.is)) name = n.say;
        if (!std::strncmp(name, "pcm_", 4)) name = "PCM";
        size_t i = 0;
        for (; name[i] && i + 1 < sizeof f.name; ++i) f.name[i] = static_cast<char>(name[i] >= 'a' && name[i] <= 'z' ? name[i] - 32 : name[i]);
        f.name[i] = 0;
        f.rate = rate_;
        f.channels = channels_;
        const AVCodecDescriptor* d = avcodec_descriptor_get(p->codec_id);
        const bool lossy = d && (d->props & AV_CODEC_PROP_LOSSY) && !(d->props & AV_CODEC_PROP_LOSSLESS);
        f.bits = lossy ? 0 : p->bits_per_raw_sample ? p->bits_per_raw_sample : p->bits_per_coded_sample;
        f.frames = static_cast<uint64_t>(std::max<int64_t>(0, length_));
    }

    uint64_t read(float* out, uint64_t frames) {
        uint64_t done = 0;
        if (exact_) frames = std::min<uint64_t>(frames, static_cast<uint64_t>(std::max<int64_t>(0, length_ - at_)));
        while (done < frames) {
            const size_t have = (held_.size() - from_) / static_cast<size_t>(channels_);
            if (!have) { if (!next() || !take()) break; continue; }
            const size_t n = std::min<size_t>(have, static_cast<size_t>(frames - done)), c = static_cast<size_t>(channels_);
            std::copy_n(held_.begin() + static_cast<std::ptrdiff_t>(from_), n * c, out + done * c);
            from_ += n * c;
            at_ += static_cast<int64_t>(n);
            done += n;
        }
        return done;
    }

    // Files are indexed by packet, and some decoders need a run-up before they sound right. So land early, then
    // decode and throw away up to the exact frame. In Ogg, FFmpeg's times after a jump are wrong until the next page (seen
    // in 6.1), so start further back there and keep correcting.
    bool seek(uint64_t to) {
        const int64_t want = static_cast<int64_t>(to);
        const bool ogg = !std::strcmp(file_->iformat->name, "ogg");
        for (const int64_t early : {ogg ? static_cast<int64_t>(rate_) * 5 : static_cast<int64_t>(rate_) / 4, static_cast<int64_t>(rate_) * 15, INT64_MAX}) {
            const int64_t aim = early > want ? 0 : want - early;
            // The start is a second before the first sound: AAC keeps a silent run-up there that the decoder needs.
            const int64_t ts = origin_ + av_rescale_q(aim ? aim : -rate_, {1, rate_}, stream_->time_base);
            if (avformat_seek_file(file_.get(), stream_->index, INT64_MIN, ts, ts, 0) < 0
                && av_seek_frame(file_.get(), stream_->index, aim ? ts : origin_, AVSEEK_FLAG_BACKWARD) < 0) { if (!aim) return false; continue; }
            avcodec_flush_buffers(codec_.get());
            ended_ = drained_ = false;
            held_.clear();
            from_ = 0;
            if (!next()) { if (!aim) return false; continue; }
            at_ = when(aim);
            if (at_ > want && aim) continue;     // landed late: start further back
            take();
            while (at_ < want) {
                const size_t c = static_cast<size_t>(channels_), have = (held_.size() - from_) / c;
                if (!have) {
                    if (!next() || !take()) return true;                 // past the end: the next read says so
                    if (ogg) at_ = when(at_);
                    continue;
                }
                const size_t n = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(have), want - at_));
                from_ += n * c;
                at_ += static_cast<int64_t>(n);
            }
            if (at_ == want || !aim) return true;
        }
        return false;
    }

    int kbps() const { return static_cast<int>((bps_ > 0 ? bps_ : static_cast<double>(stream_->codecpar->bit_rate)) / 1000 + 0.5); }

private:
    // Where frame_ belongs, or `guess` if it doesn't say.
    int64_t when(int64_t guess) const {
        const int64_t t = frame_->best_effort_timestamp;
        return t == AV_NOPTS_VALUE ? guess : av_rescale_q(t - origin_, stream_->time_base, {1, rate_});
    }

    // M4A says exactly how long the sound is, and the encoder's padding after it would be a gap before the next track.
    void measure() {
        const bool m4a = !std::strncmp(file_->iformat->name, "mov", 3);
        if (stream_->duration != AV_NOPTS_VALUE && stream_->duration > 0) {
            length_ = av_rescale_q(stream_->duration, stream_->time_base, {1, rate_});
            exact_ = m4a;
        } else if (file_->duration != AV_NOPTS_VALUE && file_->duration > 0) {
            length_ = av_rescale_q(file_->duration, {1, AV_TIME_BASE}, {1, rate_});
        }
        if (stream_->codecpar->codec_id == AV_CODEC_ID_OPUS) length_ = std::max<int64_t>(0, length_ - stream_->codecpar->initial_padding);
        // iTunes writes it in a comment instead: zero, silence before, silence after, length.
        const AVDictionaryEntry* e = m4a ? av_dict_get(file_->metadata, "iTunSMPB", nullptr, 0) : nullptr;
        unsigned before = 0, after = 0;
        unsigned long long real = 0;
        if (e && std::sscanf(e->value, " %*x %x %x %llx", &before, &after, &real) == 3 && real > 0) {
            const int coded = stream_->codecpar->sample_rate;            // half the real rate in some files
            const int64_t n = coded > 0 ? av_rescale(static_cast<int64_t>(real), rate_, coded) : 0;
            if (n > 0 && n <= length_) length_ = n;
        }
    }

    // Decodes the next piece into frame_. A damaged packet is skipped; a run of them is the end.
    bool next() {
        int bad = 0;
        while (!ended_) {
            const int r = avcodec_receive_frame(codec_.get(), frame_.get());
            if (r >= 0) { if (frame_->nb_samples > 0) return true; continue; }
            if (r != AVERROR(EAGAIN)) { if (r == AVERROR_EOF || ++bad > 100) break; }
            const int g = av_read_frame(file_.get(), packet_.get());
            if (g < 0) {
                if (drained_) break;
                drained_ = true;
                avcodec_send_packet(codec_.get(), nullptr);
                continue;
            }
            drained_ = false;
            if (packet_->stream_index == stream_->index) {
                if (packet_->duration > 0) {     // an average over about a second, so it can be read
                    const double s = static_cast<double>(packet_->duration) * av_q2d(stream_->time_base), now = packet_->size * 8 / s;
                    bps_ = bps_ > 0 ? bps_ + (now - bps_) * std::min(1.0, s) : now;
                }
                if (avcodec_send_packet(codec_.get(), packet_.get()) < 0 && ++bad > 100) { av_packet_unref(packet_.get()); break; }
            }
            av_packet_unref(packet_.get());
        }
        ended_ = true;
        return false;
    }

    // Turns frame_ into interleaved floats in held_. False if the sound changed into something else part way.
    bool take() {
        const AVFrame& f = *frame_;
        if (f.sample_rate != rate_ || channelsOf(&f) != channels_) { ended_ = true; return false; }
        const size_t n = static_cast<size_t>(f.nb_samples), c = static_cast<size_t>(channels_);
        held_.resize(n * c);
        from_ = 0;
        const AVSampleFormat kind = static_cast<AVSampleFormat>(f.format);
        const bool apart = av_sample_fmt_is_planar(kind);
        const auto copy = [&](auto sample) {
            for (size_t ch = 0; ch < c; ++ch) {
                const uint8_t* from = f.extended_data[apart ? ch : 0];
                for (size_t i = 0; i < n; ++i) held_[i * c + ch] = sample(from, apart ? i : i * c + ch);
            }
        };
        switch (av_get_packed_sample_fmt(kind)) {
        case AV_SAMPLE_FMT_U8: copy([](const uint8_t* p, size_t i) { return static_cast<float>(p[i] - 128) / 128.0f; }); break;
        case AV_SAMPLE_FMT_S16: copy([](const uint8_t* p, size_t i) { return static_cast<float>(reinterpret_cast<const int16_t*>(p)[i]) / 32768.0f; }); break;
        case AV_SAMPLE_FMT_S32: copy([](const uint8_t* p, size_t i) { return static_cast<float>(reinterpret_cast<const int32_t*>(p)[i] / 2147483648.0); }); break;
        case AV_SAMPLE_FMT_FLT: copy([](const uint8_t* p, size_t i) { return reinterpret_cast<const float*>(p)[i]; }); break;
        case AV_SAMPLE_FMT_DBL: copy([](const uint8_t* p, size_t i) { return static_cast<float>(reinterpret_cast<const double*>(p)[i]); }); break;
        default: ended_ = true; held_.clear(); return false;
        }
        return true;
    }

    Own<AVFormatContext> file_;
    Own<AVCodecContext> codec_;
    Own<AVPacket> packet_;
    Own<AVFrame> frame_;
    AVStream* stream_ = nullptr;
    int rate_ = 0, channels_ = 0;
    int64_t origin_ = 0, at_ = 0;                // the first frame's timestamp, and the frame the next read starts at
    int64_t length_ = 0;
    bool exact_ = false;                         // whether to stop there
    std::vector<float> held_;
    size_t from_ = 0;
    bool ended_ = false, drained_ = false;
    double bps_ = 0;
};

// Nothing may be thrown across the socket.
void* fileOpen(const char* path, kwomo_format* format, char* why, size_t size) noexcept {
    try {
        auto f = std::make_unique<File>();
        if (const char* wrong = f->open(path)) { std::snprintf(why, size, "%s", wrong); return nullptr; }
        f->describe(*format);
        return f.release();
    } catch (...) { std::snprintf(why, size, "there isn't enough memory"); return nullptr; }
}
uint64_t fileRead(void* f, float* out, uint64_t frames) noexcept { try { return static_cast<File*>(f)->read(out, frames); } catch (...) { return 0; } }
int fileSeek(void* f, uint64_t frame) noexcept { try { return static_cast<File*>(f)->seek(frame); } catch (...) { return 0; } }
int fileKbps(void* f) noexcept { return static_cast<File*>(f)->kbps(); }
void fileClose(void* f) noexcept { delete static_cast<File*>(f); }

int fileTags(const char* path, kwomo_tags* t) noexcept {
    try {
        const auto f = openFile(path);
        if (!f) return 0;
        const auto fill = [&](const char* key, char* out, size_t size) {
            const AVDictionaryEntry* e = av_dict_get(f->metadata, key, nullptr, 0);
            for (unsigned i = 0; !e && i < f->nb_streams; ++i)       // Ogg keeps them with the sound
                if (f->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) e = av_dict_get(f->streams[i]->metadata, key, nullptr, 0);
            if (e) std::snprintf(out, size, "%s", e->value);
            return e != nullptr;
        };
        const bool a = fill("title", t->title, sizeof t->title), b = fill("artist", t->artist, sizeof t->artist);
        return fill("album", t->album, sizeof t->album) || a || b;
    } catch (...) { return 0; }
}

const kwomo_decoder decoder{sizeof(kwomo_decoder), kExtensions, fileOpen, fileRead, fileSeek, fileKbps, fileClose, fileTags};
const kwomo_module_info info{sizeof(kwomo_module_info), KWOMO_MODULE_API, "FFmpeg", "Plays M4A, Ogg, Opus, WMA and more", &decoder};

} // namespace

extern "C" KWOMO_EXPORT const kwomo_module_info* kwomo_module(void) {
    av_log_set_level(AV_LOG_QUIET);
    return &info;
}
