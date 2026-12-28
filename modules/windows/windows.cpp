// Plays M4A (AAC and Apple Lossless) and WMA on Windows with the decoders Windows already has, through Media Foundation.
// Nothing of theirs is shipped with kWomo.

#include "../../include/kwomo_module.h"
#include "mp4.h"

#include <windows.h>
#include <initguid.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propkey.h>
#include <propsys.h>
#include <propvarutil.h>
#include <shobjidl.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

constexpr char kExtensions[] = "m4a;m4b;aac;wma";
constexpr DWORD kSound = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
constexpr DWORD kAll = static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS);
constexpr DWORD kSource = static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE);

struct Release { template <class T> void operator()(T* p) const { p->Release(); } };
template <class T> using Com = std::unique_ptr<T, Release>;

// Started once and left running. Keeping the shared apartment alive means any of kWomo's threads can use a file
// another one opened.
bool started() {
    static const bool ok = [] {
        CO_MTA_USAGE_COOKIE cookie;
        return SUCCEEDED(CoIncrementMTAUsage(&cookie)) && SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    }();
    return ok;
}

std::wstring wide(const char* s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    w.resize(static_cast<size_t>(n - 1));
    return w;
}

class File {
public:
    const char* open(const char* path) {         // what went wrong, or nullptr
        if (!started()) return "Windows' own decoders aren't available";
        const std::wstring name = wide(path);
        IMFByteStream* bytes = nullptr;
        // Opened as bytes, so that a file which is really a list of web addresses is never followed.
        if (FAILED(MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE, name.c_str(), &bytes)))
            return "it couldn't be opened";
        bytes_.reset(bytes);
        IMFSourceReader* reader = nullptr;
        if (FAILED(MFCreateSourceReaderFromByteStream(bytes, nullptr, &reader))) return "Windows can't read this kind of file";
        reader_.reset(reader);
        if (FAILED(reader->SetStreamSelection(kAll, FALSE)) || FAILED(reader->SetStreamSelection(kSound, TRUE)))
            return "there's no sound in it that Windows can play";

        IMFMediaType* native = nullptr;
        if (FAILED(reader->GetNativeMediaType(kSound, 0, &native))) return "there's no sound in it that Windows can play";
        const Com<IMFMediaType> in(native);
        GUID kind{};
        in->GetGUID(MF_MT_SUBTYPE, &kind);
        const int codedRate = static_cast<int>(MFGetAttributeUINT32(in.get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, 0));
        const UINT32 codedBits = MFGetAttributeUINT32(in.get(), MF_MT_AUDIO_BITS_PER_SAMPLE, 0);
        const bool alac = kind.Data1 == 0x6C61 || kind.Data1 == 0x616C6163;
        name_ = kind.Data1 == 0x1610 || kind.Data1 == 0x00FF ? "AAC" : alac ? "ALAC"
              : kind.Data1 >= 0x0160 && kind.Data1 <= 0x0163 ? "WMA" : "SOUND";
        bits_ = alac || kind.Data1 == 0x0163 ? static_cast<int>(codedBits) : 0;

        kbps_ = static_cast<int>((MFGetAttributeUINT32(in.get(), MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 0) * 8ull + 500) / 1000);
        if (alac) kbps_ = 0;

        IMFMediaType* wanted = nullptr;
        if (FAILED(MFCreateMediaType(&wanted))) return "there isn't enough memory";
        const Com<IMFMediaType> out(wanted);
        out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        out->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
        if (FAILED(reader->SetCurrentMediaType(kSound, nullptr, out.get()))) return "Windows here can't play this kind of sound";
        IMFMediaType* got = nullptr;
        if (FAILED(reader->GetCurrentMediaType(kSound, &got))) return "Windows here can't play this kind of sound";
        const Com<IMFMediaType> now(got);
        rate_ = static_cast<int>(MFGetAttributeUINT32(now.get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, 0));
        channels_ = static_cast<int>(MFGetAttributeUINT32(now.get(), MF_MT_AUDIO_NUM_CHANNELS, 0));
        if (rate_ <= 0 || channels_ < 1 || channels_ > 8) return "its sound format isn't supported";

        measure(name.c_str(), codedRate);
        if (!next()) return "the file is damaged";
        if (!skip(lead_)) return "the file is damaged";
        at_ = 0;
        return nullptr;
    }

    void describe(kwomo_format& f) const {
        std::snprintf(f.name, sizeof f.name, "%s", name_.c_str());
        f.rate = rate_;
        f.channels = channels_;
        f.bits = bits_;
        f.frames = static_cast<uint64_t>(std::max<int64_t>(0, length_));
    }

    uint64_t read(float* out, uint64_t frames) {
        uint64_t done = 0;
        if (exact_) frames = std::min<uint64_t>(frames, static_cast<uint64_t>(std::max<int64_t>(0, length_ - at_)));
        const size_t c = static_cast<size_t>(channels_);
        while (done < frames) {
            const size_t have = (held_.size() - from_) / c;
            if (!have) { if (!next()) break; continue; }
            const size_t n = std::min<size_t>(have, static_cast<size_t>(frames - done));
            std::copy_n(held_.begin() + static_cast<std::ptrdiff_t>(from_), n * c, out + done * c);
            from_ += n * c;
            at_ += static_cast<int64_t>(n);
            done += n;
        }
        return done;
    }

    // Windows lands near the place asked for, not on it, and a lossy decoder needs a run-up. So aim early, ask the
    // first piece where it belongs, and throw away up to the exact frame.
    bool seek(uint64_t to) {
        const int64_t want = static_cast<int64_t>(to) + lead_;
        for (const int64_t early : {static_cast<int64_t>(rate_) / 2, static_cast<int64_t>(rate_) * 15, INT64_MAX}) {
            const int64_t aim = early > want ? 0 : want - early;
            PROPVARIANT where;
            PropVariantInit(&where);
            where.vt = VT_I8;
            where.hVal.QuadPart = MFllMulDiv(aim ? aim + origin_ : 0, 10000000, rate_, rate_ / 2);
            if (FAILED(reader_->SetCurrentPosition(GUID_NULL, where))) return false;
            ended_ = false;
            if (!next()) { if (!aim) return false; continue; }
            if (when_ > want && aim) continue;   // landed late: start further back
            if (skip(std::max<int64_t>(0, want - when_))) at_ = static_cast<int64_t>(to);
            return true;                         // past the end: the next read says so
        }
        return false;
    }

    int kbps() const { return kbps_; }

private:
    // M4A says how much of what comes out is the song and how much the encoder's padding, which would be a gap
    // before the next track.
    void measure(const wchar_t* path, int codedRate) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(reader_->GetPresentationAttribute(kSource, MF_PD_DURATION, &v)) && v.vt == VT_UI8)
            length_ = MFllMulDiv(static_cast<LONGLONG>(v.uhVal.QuadPart), rate_, 10000000, 0);
        PropVariantClear(&v);
        if (GetEnvironmentVariableW(L"KWOMO_MF_RAW", nullptr, 0)) return;       // for tests/mfcheck: nothing trimmed
        std::FILE* f = _wfopen(path, L"rb");
        if (!f) return;
        const Mp4Trim t = readMp4Trim(f);
        std::fclose(f);
        if (!t.known) return;
        // iTunes counts at the header's rate, which is half the real one in some files.
        const int coded = t.fromComment && codedRate > 0 ? codedRate : t.timescale;
        if (coded <= 0) return;
        const int64_t before = MFllMulDiv(t.before, rate_, coded, coded / 2), real = MFllMulDiv(t.length, rate_, coded, coded / 2);
        if (before < 0 || before > rate_ || real <= 0) return;
        lead_ = before;
        length_ = real;
        exact_ = true;
    }

    bool skip(int64_t frames) {
        const size_t c = static_cast<size_t>(channels_);
        while (frames > 0) {
            const size_t have = (held_.size() - from_) / c;
            if (!have) { if (!next()) return false; continue; }
            const size_t n = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(have), frames));
            from_ += n * c;
            frames -= static_cast<int64_t>(n);
        }
        return true;
    }

    // Where a piece belongs, counting from the first one. Windows stamps the first piece of a WMA file a whole
    // piece late, and WMA keeps time only to the millisecond, so a stamp that close to a whole number of pieces
    // means that number of pieces.
    int64_t place(int64_t stamp, int64_t size) {
        if (origin_ < 0) { origin_ = stamp; block_ = size; }
        const int64_t from = stamp - origin_;
        if (block_ <= 0 || from <= 0) return from;
        const int64_t whole = (from + block_ / 2) / block_ * block_;
        return std::abs(whole - from) <= rate_ / 1000 + 2 ? whole : from;
    }

    // Decodes the next piece into held_.
    bool next() {
        held_.clear();
        from_ = 0;
        while (!ended_) {
            DWORD flags = 0;
            LONGLONG time = 0;
            IMFSample* got = nullptr;
            const HRESULT r = reader_->ReadSample(kSound, 0, nullptr, &flags, &time, &got);
            const Com<IMFSample> sample(got);
            // A change of format part way is the end: kWomo was told one rate and one set of channels.
            if (FAILED(r) || (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED))) break;
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) ended_ = true;
            if (!sample) continue;
            IMFMediaBuffer* all = nullptr;
            if (FAILED(sample->ConvertToContiguousBuffer(&all))) break;
            const Com<IMFMediaBuffer> buffer(all);
            BYTE* data = nullptr;
            DWORD bytes = 0;
            if (FAILED(buffer->Lock(&data, nullptr, &bytes))) break;
            const size_t n = bytes / sizeof(float) / static_cast<size_t>(channels_) * static_cast<size_t>(channels_);
            held_.resize(n);
            if (n) std::memcpy(held_.data(), data, n * sizeof(float));
            buffer->Unlock();
            if (!n) continue;
            when_ = place(MFllMulDiv(time, rate_, 10000000, 5000000), static_cast<int64_t>(n) / channels_);
            return true;
        }
        ended_ = true;
        return false;
    }

    Com<IMFByteStream> bytes_;
    Com<IMFSourceReader> reader_;
    std::string name_;
    int rate_ = 0, channels_ = 0, bits_ = 0, kbps_ = 0;
    int64_t lead_ = 0;                           // the encoder's run-up, thrown away
    int64_t length_ = 0, at_ = 0;                // the song's length, and the frame the next read starts at
    int64_t when_ = 0;                           // where Windows says the piece in held_ belongs
    bool exact_ = false;                         // whether to stop at length_
    int64_t origin_ = -1, block_ = 0;            // the first piece's stamp and size
    std::vector<float> held_;
    size_t from_ = 0;
    bool ended_ = false;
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
        if (!started()) return 0;
        std::wstring name = wide(path);
        std::replace(name.begin(), name.end(), L'/', L'\\');       // the shell won't take the other slash
        IPropertyStore* got = nullptr;
        if (FAILED(SHGetPropertyStoreFromParsingName(name.c_str(), nullptr, GPS_DEFAULT, IID_IPropertyStore, reinterpret_cast<void**>(&got)))) return 0;
        const Com<IPropertyStore> store(got);
        const auto fill = [&](const PROPERTYKEY& key, char* out, size_t size) {
            PROPVARIANT v;
            PropVariantInit(&v);
            bool said = false;
            if (SUCCEEDED(store->GetValue(key, &v)) && v.vt != VT_EMPTY) {
                wchar_t* text = nullptr;
                if (SUCCEEDED(PropVariantToStringAlloc(v, &text))) {       // several artists come joined
                    const std::wstring w(text);
                    CoTaskMemFree(text);
                    std::string s(w.size() * 3 + 1, '\0');
                    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], static_cast<int>(s.size()), nullptr, nullptr);
                    if (n > 1) { std::snprintf(out, size, "%s", s.c_str()); said = true; }
                }
            }
            PropVariantClear(&v);
            return said;
        };
        const bool a = fill(PKEY_Title, t->title, sizeof t->title), b = fill(PKEY_Music_Artist, t->artist, sizeof t->artist);
        return fill(PKEY_Music_AlbumTitle, t->album, sizeof t->album) || a || b;
    } catch (...) { return 0; }
}

const kwomo_decoder decoder{sizeof(kwomo_decoder), kExtensions, fileOpen, fileRead, fileSeek, fileKbps, fileClose, fileTags};
const kwomo_module_info info{sizeof(kwomo_module_info), KWOMO_MODULE_API, "Windows", "Plays M4A and WMA with Windows' own decoders", &decoder};

} // namespace

extern "C" KWOMO_EXPORT const kwomo_module_info* kwomo_module(void) { return &info; }
