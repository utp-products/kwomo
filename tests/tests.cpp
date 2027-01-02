// Checks the parts you'd hear go wrong. Makes its own WAV files; pass a folder of music to try real ones too.
#include "Decoder.h"
#include "Engine.h"
#include "Find.h"
#include "Json.h"
#include "Modules.h"
#include "Defaults.h"
#include "Instance.h"
#include "Playlist.h"
#include "Programs.h"
#include "Skin.h"
#include "Tags.h"
#include "../modules/windows/mp4.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <functional>

using namespace kwomo;
namespace fs = std::filesystem;

static int fails = 0, passes = 0;
static void check(bool ok, const std::string& what) {
    ok ? ++passes : ++fails;
    if (!ok) std::printf("FAIL %s\n", what.c_str());
}

static const double kTau = 6.283185307179586;

// A 16-bit WAV holding part of one long 441 Hz tone, starting `offset` frames in.
static std::string tone(const fs::path& p, int rate, int channels, int frames, int offset = 0, double loud = 20000) {
    std::ofstream o(p, std::ios::binary);
    const auto u32 = [&](uint32_t v) { o.write(reinterpret_cast<char*>(&v), 4); };
    const auto u16 = [&](uint16_t v) { o.write(reinterpret_cast<char*>(&v), 2); };
    const uint32_t bytes = static_cast<uint32_t>(frames * channels * 2);
    o << "RIFF"; u32(36 + bytes); o << "WAVEfmt "; u32(16); u16(1); u16(static_cast<uint16_t>(channels));
    u32(static_cast<uint32_t>(rate)); u32(static_cast<uint32_t>(rate * channels * 2)); u16(static_cast<uint16_t>(channels * 2)); u16(16);
    o << "data"; u32(bytes);
    for (int i = 0; i < frames; ++i)
        for (int c = 0; c < channels; ++c)
            u16(static_cast<uint16_t>(static_cast<int16_t>(loud * std::sin(kTau * 441 * (i + offset) / rate))));
    return p.string();
}

// A plain FLAC file whose samples count up, so any one of them says where it came from.
static std::string flacRamp(int blocks) {
    const auto be = [](std::string& s, uint64_t v, int bytes) { while (bytes--) s += static_cast<char>(v >> (8 * bytes)); };
    const auto crc = [](const std::string& s, unsigned poly, int bits) {
        unsigned c = 0;
        for (const unsigned char b : s) {
            c ^= static_cast<unsigned>(b) << (bits - 8);
            for (int i = 0; i < 8; ++i) c = (c & 1u << (bits - 1) ? c << 1 ^ poly : c << 1) & ((1u << bits) - 1);
        }
        return c;
    };
    std::string out = "fLaC";
    be(out, 34, 4);                              // the first header block, 34 bytes long
    be(out, 4096, 2); be(out, 4096, 2); be(out, 0, 6);
    be(out, 44100ull << 44 | 15ull << 36 | static_cast<uint64_t>(blocks) * 4096, 8);
    out.append(16, '\0');
    be(out, 0x81000008, 4);                      // and a last one, all padding: most files have more than one
    out.append(8, '\0');
    for (int b = 0; b < blocks; ++b) {
        std::string f = "\xFF\xF8\xC9\x08";
        if (b < 128) f += static_cast<char>(b);  // fewer than 2,048
        else { f += static_cast<char>(0xC0 | b >> 6); f += static_cast<char>(0x80 | (b & 63)); }
        f += static_cast<char>(crc(f, 0x07, 8));
        f += '\x02';                             // stored as it is
        for (int i = 0; i < 4096; ++i) be(f, static_cast<uint16_t>(b * 32 + i / 128), 2);
        be(f, crc(f, 0x8005, 16), 2);
        out += f;
    }
    return out;
}

struct Heard {
    std::vector<float> left;
    std::vector<unsigned> order;
    bool ended = false;
};

// Plays to the end faster than real time, waiting for the reader where a sound card would take its time.
static Heard listen(Engine& e, double most = 30, const std::function<void(double)>& each = {}) {
    Heard h;
    bool end = false;
    e.onEnd = [&] { end = true; };
    std::vector<float> b(1024);
    const auto began = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    while (!end && h.left.size() < most * e.rate() && std::chrono::steady_clock::now() - began < std::chrono::seconds(20)) {
        e.pull(b.data(), 512);
        for (int i = 0; i < 512; ++i) h.left.push_back(b[static_cast<size_t>(i) * 2]);
        const Now n = e.now();
        if (n.id && (h.order.empty() || h.order.back() != n.id)) h.order.push_back(n.id);
        if (each) each(static_cast<double>(h.left.size()) / e.rate());
#ifdef _WIN32
        std::this_thread::sleep_for(std::chrono::milliseconds(2));      // its threads take longer to wake
#else
        std::this_thread::sleep_for(std::chrono::microseconds(150));
#endif
    }
    h.ended = end;
    return h;
}

// Biggest departure from a smooth tone: a tone is exactly predictable from its last two samples, a gap or click isn't.
static double roughness(const std::vector<float>& s, int rate, size_t from, size_t to) {
    const double k = 2 * std::cos(kTau * 441 / rate);
    double worst = 0;
    for (size_t i = from + 2; i < std::min(to, s.size()); ++i) worst = std::max(worst, std::fabs(s[i] - (k * s[i - 1] - s[i - 2])));
    return worst;
}

static size_t sounding(const std::vector<float>& s) {
    size_t end = s.size();
    while (end && std::fabs(s[end - 1]) < 0.02f) --end;
    return end;
}

int main(int argc, char** argv) {
    const fs::path dir = fs::temp_directory_path() / "kwomo-tests";
    fs::remove_all(dir);
    fs::create_directories(dir / "sub");
    if (argc < 2) {                              // with a folder of music, use the real modules
        const fs::path mine = dir / "modules";
        fs::create_directories(mine);
        for (const auto& f : fs::recursive_directory_iterator(fs::exists(TEST_MODULES) ? TEST_MODULES : "test-modules")) if (f.is_regular_file()) fs::copy_file(f, mine / f.path().filename(), fs::copy_options::overwrite_existing);
        std::ofstream(mine / "broken.so") << "not a library";
        SDL_setenv_unsafe("KWOMO_MODULES", mine.string().c_str(), 1);
    }
    modules();                                   // now, so loading them doesn't hold up a sound check
#if !defined(_WIN32)
    if (argc < 2) {   // modules
        const auto& all = modules();
        check(all.size() == 2 && all[0].name == "Beep" && all[0].trouble.empty(), "loads a module written in C");
        check(all.size() == 2 && !all[1].trouble.empty() && !all[1].decoder, "says why another wouldn't load");
        const std::string beep = (dir / "a.beep").string();
        std::ofstream(beep) << "BEEP 5000";
        std::string why;
        auto d = openDecoder(beep, why);
        check(d && d->format().name == "BEEP" && d->format().frames == 5000 && looksPlayable(beep), "a module plays what kWomo doesn't");
        float b[4] = {};
        check(d && d->seek(1234) && d->read(b, 4) == 4 && b[0] == 0.234f && d->kbps() == 0, "and jumps");
        check(readTags(beep).title == "Beep", "and says what it's called");
        std::ofstream(dir / "b.beep") << "nope";
        check(!openDecoder((dir / "b.beep").string(), why) && why == "it doesn't beep", "or why it can't: " + why);
    }
#endif

    {   // no gap between files
        const std::string a = tone(dir / "a.wav", 44100, 2, 44100), b = tone(dir / "b.wav", 44100, 2, 44100, 44100);
        Engine e(44100);
        std::vector<std::pair<unsigned, double>> lengths;
        e.onLength = [&](unsigned id, double s) { lengths.push_back({id, s}); };
        e.setQueue({{1, a}, {2, b}});
        e.play(1);
        const Heard h = listen(e);
        check(h.ended, "reaches the end");
        check(h.order == std::vector<unsigned>{1, 2}, "plays both, in order");
        check(std::abs(static_cast<int>(sounding(h.left)) - 88200) < 200, "is exactly as long as both files: " + std::to_string(sounding(h.left)));
        check(roughness(h.left, 44100, 2000, 87000) < 0.002, "no gap or click at the join");
        check(e.gaps() == 0, "never runs dry");
        check(lengths.size() == 2 && std::fabs(lengths[0].second - 1) < 1e-6, "reports lengths");
        check(e.now().state == Now::Stopped, "stops at the end");
    }
    {   // resampled, and still no gap
        const std::string a = tone(dir / "c.wav", 44100, 2, 44100), b = tone(dir / "d.wav", 44100, 2, 44100, 44100);
        Engine e(48000);
        e.setQueue({{1, a}, {2, b}});
        e.play(1);
        const Heard h = listen(e);
        check(roughness(h.left, 48000, 2000, 94000) < 0.004, "no gap when converting 44.1 to 48 kHz: " + std::to_string(roughness(h.left, 48000, 2000, 94000)));
        check(std::abs(static_cast<int>(sounding(h.left)) - 96000) < 300, "right length after converting");
    }
    {   // a mixture, with a missing file and a broken one in the middle
        std::ofstream(dir / "bad.flac", std::ios::binary) << "fLaCnot really";
        std::ofstream(dir / "text.mp3", std::ios::binary) << "this is a shopping list";
        Engine e(44100);
        std::vector<unsigned> trouble;
        e.onTrouble = [&](unsigned id, const std::string& why) { trouble.push_back(id); check(!why.empty(), "says why"); };
        e.setQueue({{1, tone(dir / "e.wav", 22050, 1, 11025)}, {2, (dir / "nowhere.wav").string()}, {3, (dir / "bad.flac").string()},
                    {4, (dir / "text.mp3").string()}, {5, tone(dir / "f.wav", 96000, 2, 48000)}});
        e.play(1);
        const Heard h = listen(e);
        check(h.ended && h.order == std::vector<unsigned>{1, 5}, "skips what it can't play and carries on");
        check(trouble == std::vector<unsigned>{2, 3, 4}, "reports each one once");
        check(std::abs(static_cast<int>(sounding(h.left)) - 44100) < 400, "mixed rates and mono come out the right length: " + std::to_string(sounding(h.left)));
    }
    {   // nothing playable at all
        Engine e(44100);
        e.setQueue({{1, (dir / "nowhere.wav").string()}});
        e.play(1);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        check(e.now().state == Now::Stopped, "stops if nothing can be played");
    }
    {   // someone speaks, and the music waits
        Engine e(44100);
        std::vector<float> words(44100), b(1024), left;
        for (size_t i = 0; i < words.size(); ++i) words[i] = 0.5f * static_cast<float>(std::sin(static_cast<double>(i) * 0.05)) * std::min(1.0f, static_cast<float>(std::min(i, words.size() - i)) / 500);
        const auto hear = [&](int n) { left.clear(); for (int i = 0; i < n; ++i) { e.pull(b.data(), 512); for (size_t k = 0; k < 1024; k += 2) left.push_back(b[k]); } };
        const auto jump = [&] { float most = 0; for (size_t i = 1; i < left.size(); ++i) most = std::max(most, std::fabs(left[i] - left[i - 1])); return most; };
        e.speak(words);
        hear(10);
        check(e.now().spoken && e.now().state == Now::Stopped && e.now().peak[0] > 0.3f, "speaks with nothing on, and the meters show it");
        hear(90);
        check(!e.now().spoken && std::fabs(left.back()) < 1e-3f, "and is done when done");
        e.setQueue({{1, tone(dir / "wait.wav", 44100, 2, 44100 * 20)}});
        e.play(1);
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        hear(20);
        const double at = e.now().seconds;
        e.speak(words);
        hear(40);
        check(e.now().spoken && e.now().state == Now::Playing && e.now().seconds == at, "the music waits");
        check(jump() < 0.08f, "without a click: " + std::to_string(jump()));
        hear(66);
        check(!e.now().spoken && e.now().seconds > at + 0.1 && e.now().seconds < at + 0.5, "and carries on from there");
        check(jump() < 0.08f && e.gaps() == 0, "without a click either: " + std::to_string(jump()));
        e.speak(words);
        hear(10);
        e.seek(3);
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        hear(4);
        check(!e.now().spoken && jump() < 0.08f && std::fabs(e.now().seconds - 3) < 0.1, "hushes at once when you do something, without a click: " + std::to_string(jump()));
        e.speak(words);
        hear(5);
        e.setVolume(0);
        hear(5);
        check(std::fabs(left.back()) < 1e-3f, "minds the volume");
    }
    {   // seeking, pausing, volume
        const std::string a = tone(dir / "g.wav", 44100, 2, 44100 * 20);
        Engine e(44100);
        e.setQueue({{1, a}});
        e.play(1, 5);
        std::vector<float> b(1024);
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        e.pull(b.data(), 512);
        check(std::fabs(e.now().seconds - 5) < 0.05, "starts where told");
        e.seek(12);
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        e.pull(b.data(), 512);
        check(std::fabs(e.now().seconds - 12) < 0.05, "jumps to a time");
        e.pause(true);
        for (int i = 0; i < 10; ++i) e.pull(b.data(), 512);
        const double at = e.now().seconds;
        for (int i = 0; i < 40; ++i) e.pull(b.data(), 512);
        check(e.now().seconds == at && std::fabs(b[1022]) < 1e-3f, "pause holds its place and goes quiet");
        check(e.now().state == Now::Paused, "says it's paused");
        e.pause(false);
        e.setVolume(0.5f);
        float top = 0;
        for (int i = 0; i < 40; ++i) { e.pull(b.data(), 512); if (i > 10) for (float x : b) top = std::max(top, std::fabs(x)); }
        check(std::fabs(top - 0.25f * 20000 / 32768) < 0.01f, "volume");
        e.seek(500);
        const Heard h = listen(e, 5);
        check(h.ended, "a jump past the end finishes the track");
        check(e.gaps() == 0, "jumping isn't counted as running dry");
    }
    {   // skipping: the old sound fades out while the new one fades in, so nothing jumps
        const std::string a = tone(dir / "k.wav", 44100, 2, 44100 * 3), b = tone(dir / "l.wav", 44100, 2, 44100 * 3, 50);
        Engine e(44100);
        e.setQueue({{1, a}, {2, b}});
        e.play(1);
        int skips = 0;
        const Heard h = listen(e, 2, [&](double t) { if (t > 0.2 * (skips + 1) && skips < 8) { ++skips; if (skips % 3) e.play(1 + skips % 2); else e.seek(1); } });
        const double r = roughness(h.left, 44100, 2000, 88000);
        check(skips == 8 && r < 0.004, "no click when skipping: " + std::to_string(r));
    }
    {   // fading
        const std::string a = tone(dir / "m.wav", 44100, 2, 44100 * 20), b = tone(dir / "n.wav", 44100, 2, 44100 * 20, 50);
        Engine e(44100);
        e.setFade(0.5, 0);
        e.setQueue({{1, a}, {2, b}});
        e.play(1);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        std::vector<float> s, part(2048);
        const auto take = [&](int times) { for (int i = 0; i < times; ++i) { e.pull(part.data(), 1024); for (int f = 0; f < 1024; ++f) s.push_back(part[f * 2]); } };
        const auto top = [&](size_t from, size_t n) { float t = 0; for (size_t i = from; i < from + n; ++i) t = std::max(t, std::fabs(s[i])); return t; };
        take(20);
        const float full = top(s.size() - 2000, 2000);
        const size_t at = s.size();
        e.play(2);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        take(10);
        check(e.now().id == 2 && e.now().seconds == 0, "the next song waits for the fade");
        check(top(at, 2000) > full * 0.8f, "a skipped song starts to fade from where it was");
        e.pause(true);
        take(5);
        check(top(s.size() - 1000, 1000) < 1e-3f, "pause holds the fade");
        e.pause(false);
        take(11);                                // 21 blocks of its 0.5 s by now
        check(top(s.size() - 1000, 1000) < full * 0.1f && e.now().seconds == 0, "and dies away");
        take(30);
        check(e.now().seconds > 0.1 && top(s.size() - 2000, 2000) > full * 0.8f, "then the next one plays");
        const double r = roughness(s, 44100, 2000, s.size() - 10);
        check(r < 0.01 && e.gaps() == 0, "without a click or running dry: " + std::to_string(r));
        e.play(1);
        take(5);
        e.stop();
        take(5);
        check(top(s.size() - 1000, 1000) < 1e-3f, "stop cuts a fade short");
    }
    {
        const std::string a = tone(dir / "o.wav", 44100, 2, 44100 * 2), b = tone(dir / "p.wav", 44100, 2, 44100 * 2, 44100 * 2);
        Engine e(44100);
        e.setFade(0, 0.5);
        e.setQueue({{1, a}, {2, b}});
        e.play(1);
        const Heard h = listen(e);
        const auto top = [&](size_t from) { float t = 0; for (size_t i = from; i < from + 1000; ++i) t = std::max(t, std::fabs(h.left[i])); return t; };
        check(h.ended && sounding(h.left) > 167000 && sounding(h.left) < 176600, "between tracks: no longer, no shorter: " + std::to_string(sounding(h.left)));
        check(top(87000) < top(40000) * 0.05f && top(89000) > top(40000) * 0.8f, "each track dies away, and the next starts whole");
    }
    {   // a short track gives up only a tenth of itself, however long the fade is set to
        const std::string a = tone(dir / "s.wav", 44100, 2, 44100 * 2);
        Engine e(44100);
        e.setFade(0, 3);
        e.setQueue({{1, a}});
        e.play(1);
        const Heard h = listen(e);
        const auto top = [&](size_t from) { float t = 0; for (size_t i = from; i < from + 1000; ++i) t = std::max(t, std::fabs(h.left[i])); return t; };
        check(h.ended && top(77000) > top(40000) * 0.95f && top(87000) < top(40000) * 0.05f, "a short track is faded for a tenth of its length");
    }
    {   // and with a change of rate, which holds a little back
        const std::string a = tone(dir / "q.wav", 44100, 2, 44100 * 2 + 25), b = tone(dir / "r.wav", 44100, 2, 44100 * 2);
        Engine e(48000);
        e.setFade(0, 0.5);
        e.setQueue({{1, a}, {2, b}});
        e.play(1);
        const Heard h = listen(e);
        // either side of where the second starts, since its tone begins from nothing
        const double r = std::max(roughness(h.left, 48000, 2000, 96000), roughness(h.left, 48000, 96100, 180000));
        check(h.ended && r < 0.004, "no tick after the fade when the rate changes: " + std::to_string(r));
    }
#ifndef _WIN32
    {   // the file stays open for a jump within it. Here it's deleted first, so opening it again would fail
        const std::string a = tone(dir / "gone.wav", 44100, 2, 44100 * 20);
        Engine e(44100);
        std::atomic<int> trouble{0};
        e.onTrouble = [&](unsigned, const std::string&) { ++trouble; };
        e.setQueue({{1, a}});
        e.play(1);
        int jumps = 0;
        const Heard h = listen(e, 2, [&](double t) {
            if (t > 0.3 && !jumps) { fs::remove(a); ++jumps; e.seek(12); }
            if (t > 0.8 && jumps == 1) { ++jumps; e.seek(0); }
        });
        check(!trouble && !h.ended && sounding(h.left) > 80000 && e.now().seconds < 3, "keeps the file open for a jump");
    }
#endif
    {   // changing the list while the next track is already read ahead
        const std::string a = tone(dir / "h.wav", 44100, 2, 44100), b = tone(dir / "i.wav", 44100, 2, 22050), c = tone(dir / "j.wav", 44100, 2, 22050);
        Engine e(44100);
        e.setQueue({{1, a}, {2, b}, {3, c}});
        e.play(1);
        bool changed = false;
        Heard h = listen(e, 10, [&](double t) { if (!changed && t > 0.3) { changed = true; e.setQueue({{1, a}, {3, c}}); } });
        check(h.ended && h.order == std::vector<unsigned>{1, 3}, "a removed track isn't played");
        check(std::abs(static_cast<int>(sounding(h.left)) - 66150) < 300, "and leaves nothing behind: " + std::to_string(sounding(h.left)));
        e.setQueue({{1, a}});
        e.play(1);
        changed = false;
        h = listen(e, 10, [&](double t) { if (!changed && t > 0.3) { changed = true; e.setQueue({{1, a}, {4, b}}); } });
        check(h.order == std::vector<unsigned>{1, 4}, "a track added at the last minute is played");
    }
    {   // FLAC with an ID3 tag on the front, as some taggers leave it
        const std::string music = flacRamp(100);
        std::string tag("ID3\x03\0\0\0\0\x08\0", 10);     // 1,024 bytes
        tag += std::string("TIT2\0\0\0\x05\0\0\0Song", 15);
        tag.resize(10 + 1024);
        std::string wide("ID3\x03\0\0\0\x12\0\0", 10);     // and one big enough for a picture
        wide.resize(10 + (0x12 << 14));
        // dr_flac on its own reads these four bytes of the tag as "the music starts 393,216 bytes on".
        for (std::string* t : {&tag, &wide}) t->replace(42, 4, "\x81\x06\0\0", 4);
        const std::pair<const char*, std::string> kinds[] = {{"plain.flac", ""}, {"tagged.flac", tag}, {"pictured.flac", wide}, {"twice.flac", tag + wide}, {"tagged.mp3", tag}};
        for (const auto& [name, front] : kinds) {
            std::ofstream(dir / name, std::ios::binary) << front << music;
            std::string why;
            const auto d = openDecoder((dir / name).string(), why);
            std::vector<float> s(4096 * 100 + 10);
            const uint64_t n = d ? d->read(s.data(), s.size()) : 0;
            check(d && d->format().name == "FLAC" && n == 4096 * 100 && s[0] == 0 && std::lround(s[256] * 32768) == 2, std::string("starts at the start: ") + name);
            check(d && d->seek(4096 * 50 + 1280) && d->read(s.data(), 1) == 1 && std::lround(s[0] * 32768) == 50 * 32 + 10, std::string("and jumps to the right place: ") + name);
        }
        check(readTags((dir / "tagged.flac").string()).title == "Song", "and gives its title when the file has none of its own");
    }
    {   // a VU needle: 300 ms to 99%, 1 to 1.5% too far, and 0 VU for a tone at -6 dBFS unless a skin says otherwise
        Engine e(48000);
        e.setQueue({{1, tone(dir / "vu.wav", 48000, 2, 144000, 0, 32767 * 0.5)}});
        e.play(1);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        std::vector<float> at, b(96);
        for (int ms = 0; ms < 2000; ++ms) { e.pull(b.data(), 48); at.push_back(e.now().needle[0]); }     // a millisecond at a time
        const float settled = at.back(), top = *std::max_element(at.begin(), at.end());
        const auto there = std::find_if(at.begin(), at.end(), [&](float n) { return n >= 0.99f * settled; }) - at.begin();
        check(std::fabs(settled - 1) < 0.01f, "a needle settles on 0 VU: " + std::to_string(settled));
        check(there > 285 && there < 315, "takes 300 ms to get there: " + std::to_string(there));
        check(top / settled > 1.01f && top / settled < 1.016f, "and swings a little too far: " + std::to_string(top / settled));
        e.pause(true);
        for (int ms = 0; ms < 1000; ++ms) e.pull(b.data(), 48);
        check(e.now().needle[0] < 0.01f, "then falls back to rest");
        e.setZero(-12);
        e.play(1);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        for (int ms = 0; ms < 1000; ++ms) e.pull(b.data(), 48);
        check(e.now().needle[0] > 1.49f, "and a skin can say how loud 0 VU is");
        std::printf("needle: %.4f, %ld ms, %.4f\n", static_cast<double>(settled), static_cast<long>(there), static_cast<double>(top / settled));
    }
    {   // needles on the beat move just as they would, 120 ms sooner, and the sound is the same
        const auto run = [&](bool beat) {
            const std::string p = tone(dir / "hit.wav", 48000, 2, 96000, 0, 16000);
            std::fstream f(p, std::ios::binary | std::ios::in | std::ios::out);  // quiet for the first second
            f.seekp(44);
            f << std::string(48000 * 4, '\0') << std::flush;
            Engine e(48000);
            e.setOnBeat(beat);
            e.setQueue({{1, p}});
            e.play(1);
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            std::vector<float> b(96), needle, sound;
            for (int ms = 0; ms < 2100; ++ms) { e.pull(b.data(), 48); needle.push_back(e.now().needle[0]); sound.insert(sound.end(), b.begin(), b.end()); }
            return std::make_pair(needle, sound);
        };
        const auto real = run(false), beat = run(true);
        const auto half = [](const std::vector<float>& n) { return std::find_if(n.begin(), n.end(), [](float x) { return x > 0.5f; }) - n.begin(); };
        const long sooner = static_cast<long>(half(real.first) - half(beat.first));
        check(sooner > 117 && sooner < 123, "needles on the beat: " + std::to_string(sooner) + " ms sooner");
        float apart = 0;
        for (size_t i = 0; i < 1800; ++i) apart = std::max(apart, std::fabs(beat.first[i] - real.first[i + 120]));
        check(apart < 0.01f, "with the same swing: " + std::to_string(apart));
        check(real.second == beat.second, "and the same sound");
    }
    {   // the bars go by how loud it sounds, and only a recording that's cut off flat counts as clipped
        const auto shown = [&](const char* name, double loud, double most) {        // a tone this loud, cut off there
            const std::string p = tone(dir / name, 48000, 2, 48000, 0, 32767 * std::min(1.0, loud));
            if (loud > 1) {
                std::fstream f(p, std::ios::binary | std::ios::in | std::ios::out);
                f.seekp(44);
                for (int i = 0; i < 48000; ++i) { const int16_t s = static_cast<int16_t>(32767 * std::clamp(loud * std::sin(kTau * 441 * i / 48000), -most, most)); for (int c = 0; c < 2; ++c) f.write(reinterpret_cast<const char*>(&s), 2); }
            }
            Engine e(48000);
            e.setQueue({{1, p}});
            e.play(1);
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            std::vector<float> b(960);
            for (int i = 0; i < 40; ++i) e.pull(b.data(), 480);
            return e.now();
        };
        check(std::fabs(shown("l1.wav", 0.5, 1).level[0] - 0.5f) < 0.02f, "a tone at half strength shows as half");
        const Now full = shown("l2.wav", 0.998, 1), cut = shown("l3.wav", 2, 1), low = shown("l4.wav", 2, 0.9);
        check(!full.clipped[0] && full.peak[0] > 0.99f, "loud isn't clipped");
        check(cut.clipped[0] && cut.clipped[1], "cut off flat is");
        check(!low.clipped[0], "but not when it's turned down after");
    }
    {   // repeating
        const std::string a = tone(dir / "r1.wav", 44100, 2, 22050), b = tone(dir / "r2.wav", 44100, 2, 22050, 22050), gone = (dir / "nowhere.wav").string();
        Engine e(44100);
        e.setQueue({{1, a}, {2, b}}, Engine::All);
        e.play(1);
        Heard h = listen(e, 1.9);
        check(!h.ended && h.order == std::vector<unsigned>{1, 2, 1, 2}, "goes back to the top of the list");
        check(roughness(h.left, 44100, 2000, 80000) < 0.002, "with no gap there either");
        e.setQueue({{1, a}, {2, b}}, Engine::One);
        e.play(1);
        h = listen(e, 1.9);
        check(!h.ended && h.order == std::vector<unsigned>{1} && sounding(h.left) > 80000, "plays one track over and over");
        bool changed = false;
        e.play(1);
        h = listen(e, 10, [&](double t) { if (!changed && t > 0.3) { changed = true; e.setQueue({{1, a}, {2, b}}); } });
        check(h.ended && h.order == std::vector<unsigned>{1, 2}, "until told to stop repeating: " + std::to_string(h.order.size()) + " " + std::to_string(h.ended));
        e.play(2);
        changed = false;
        h = listen(e, 0.9, [&](double t) { if (!changed && t > 0.3) { changed = true; e.setQueue({{1, a}, {2, b}}, Engine::All); } });
        check(!h.ended && h.order == std::vector<unsigned>{2, 1}, "or told to start at the last moment: " + std::to_string(h.order.size()) + " " + std::to_string(h.ended));
        std::atomic<int> trouble{0};
        e.onTrouble = [&](unsigned, const std::string&) { ++trouble; };
        for (const auto loop : {Engine::All, Engine::One}) {
            trouble = 0;
            e.setQueue({{7, gone}, {8, gone}, {9, gone}}, loop);
            e.play(8);
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            check(trouble == (loop == Engine::All ? 3 : 1) && e.now().state == Now::Stopped, "gives up when there's nothing to repeat");
        }
        e.setQueue({{7, gone}, {1, a}, {8, gone}}, Engine::All);
        e.play(7);
        h = listen(e, 1.4);
        check(!h.ended && h.order == std::vector<unsigned>{1} && sounding(h.left) > 60000, "but not when one of them plays");
    }
    {   // skins
        Skin k = readSkin("\xEF\xBB\xBF# mine\r\nName = Dusk\r\nBACKGROUND = #102030\nquiet  text=#fff\nquiet text = #Fa0\nknobs = round\n");
        check(k.name == "Dusk" && k.look.back.r == 0x10 && k.look.back.b == 0x30 && k.trouble.empty(), "reads a skin, and passes over what it doesn't know");
        check(k.look.soft.r == 255 && k.look.soft.g == 170 && k.look.soft.b == 0 && k.look.text.g == Look().text.g, "short colors, and the usual ones for what's left out");
        k = readSkin("name = x\ntext = blue\nlamp #ffffff\nline = #12345g");
        check(k.trouble.find("line 2, text") == 0 && k.look.text.g == Look().text.g, "says which line is wrong and leaves that color alone");
        check(readSkin("gear = Cassette").look.gear == Look::Cassette && readSkin("gear = piano").trouble.find("gear isn't") != std::string::npos, "knows its gear");
        readSkin(std::string(3000, '=') + '\0' + "\n=\n==\nname");
        const fs::path folder = dir / "skins";
        fs::create_directories(folder);
        const auto built = findSkins("");
        check(built.size() == 12 && built[0].name == "Receiver" && !std::memcmp(&built[0].look, static_cast<const void*>(&static_cast<const Look&>(Look())), sizeof(Look)),
              "has twelve of its own, the first the same as the colors in the program");
        for (const Skin& b : built) check(b.trouble.empty() && !b.name.empty(), "whose files are right: " + b.name);
        std::ofstream(folder / "b.txt") << "panel = #010203";
        std::ofstream(folder / "a.TXT") << "name = teal\ntext = #010203";
        std::ofstream(folder / "c.png") << "name = no";
        const auto all = findSkins(folder.string());
        check(all.size() == 13 && all[1].name == "teal" && all[1].look.text.b == 3 && all[12].name == "b", "yours come after, or in place of one with the same name");
    }
    {   // taking things back
        Playlist p;
        for (const char* n : {"a", "b", "c", "d", "e", "f"}) std::ofstream(dir / (std::string(n) + ".wav")) << "x", p.add((dir / (std::string(n) + ".wav")).string());
        const auto names = [&] { std::string s; for (const Track& t : p.tracks()) s += t.title; return s; };
        const auto was = p.ids();
        p.gather({1, 4}, 2, true);
        check(names() == "acbedf", "brings tracks together, down");
        p.gather({2, 3}, 0, false);
        check(names() == "beacdf", "and up");
        p.gather({0, 1}, 1, true);
        p.gather({0}, 9, true);
        check(names() == "beacdf", "and nowhere when that makes no sense");
        const auto then = p.ids();
        p.remove({0, 2, 5});
        check(names() == "ecd", "removes several at once");
        p.any(then[0])->seconds = 7;
        p.clear();
        p.add((dir / "a.wav").string());
        check(p.at(0).id > *std::max_element(was.begin(), was.end()), "numbers are never used twice");
        const auto now = p.ids();
        p.restore(then, "mine");
        check(names() == "beacdf" && p.name() == "mine" && p.at(0).seconds == 7, "puts them back as they were, with what was learnt since");
        p.restore(was, "");
        check(names() == "abcdef", "and back again");
        p.restore(now, "");
        check(names() == "a", "and forward");
        p.forget({was[0], was[1]});
        p.restore(was, "");
        check(names() == "ab" && !p.any(now[0]) == false, "forgets what nobody needs");
        check(fileUri("/a b/c#d,e.mp3") == "file:///a%20b/c%23d,e.mp3", "names files the way other programs expect");
    }
    {   // lists
        tone(dir / "sub" / "10 ten.wav", 8000, 1, 800);
        tone(dir / "sub" / "2 two.wav", 8000, 1, 800);
        tone(dir / "sub" / "1 \xC3\xA9t\xC3\xA9.wav", 8000, 1, 800);
        std::ofstream(dir / "sub" / "cover.jpg") << "x";
        Playlist p;
        check(p.add((dir / "sub").string()) == 3, "a folder adds only music");
        check(p.at(0).title == "1 \xC3\xA9t\xC3\xA9" && p.at(1).title == "2 two" && p.at(2).title == "10 ten", "in the order a person would use");
        p.at(1).seconds = 61.6;
        p.at(1).title = "Two, the song";
        p.gather({2}, 0, false);
        check(p.at(0).title == "10 ten" && p.at(2).title == "Two, the song", "move up");
        p.gather({0}, 2, true);
        check(p.at(2).title == "10 ten", "move down");
        const std::string list = (dir / "mine.m3u8").string();
        check(p.save(list), "saves");
        std::ifstream in(list);
        const std::string text((std::istreambuf_iterator<char>(in)), {});
        check(text.find("\nsub/2 two.wav\n") != std::string::npos, "with paths that still work if the folder moves");
        Playlist q;
        check(q.add(list) == 3 && q.at(1).title == "Two, the song" && q.at(1).seconds == 62 && q.at(0).path == p.at(0).path, "opens what it saved");
        std::ofstream(dir / "win.m3u", std::ios::binary) << "\xEF\xBB\xBF#EXTM3U\r\nsub\\2 two.wav\r\n\r\nwin.m3u\r\n";
        Playlist w;
        w.add((dir / "win.m3u").string());
        check(w.size() >= 1 && w.size() < 10 && fs::exists(w.at(0).path), "a list from Windows, and one that includes itself");
        check(!p.save("/nowhere/at/all.m3u8"), "says so when it can't save");
        const unsigned id = p.at(1).id;
        p.remove(0);
        check(p.find(id) == 0 && p.find(9999) == -1, "finds a track after changes");
    }

    {   // XSPF
        const fs::path x = dir / "lists";
        fs::create_directories(x / "a & b");
        const std::string one = tone(x / "a & b" / "100% caf\xC3\xA9 #1.wav", 8000, 1, 8000), two = tone(dir / "away.wav", 8000, 1, 8000);
        Playlist p;
        p.add(one); p.add(two);
        p.at(0).title = "Salt & <Pepper>"; p.at(0).artist = "Bj\xC3\xB6rk"; p.at(0).album = "A \"B\""; p.at(0).seconds = 1.234;
        const std::string list = (x / "mine.xspf").string();
        check(p.save(list), "saves XSPF");
        Playlist q;
        check(q.add(list) == 2 && q.at(0).path == one && q.at(1).path == two, "finds the same files again");
        check(q.at(0).title == p.at(0).title && q.at(0).artist == p.at(0).artist && q.at(0).album == p.at(0).album && std::fabs(q.at(0).seconds - 1.234) < 1e-9, "keeps title, artist, album and length");
        fs::rename(x, dir / "moved");
        Playlist m;
        m.add((dir / "moved" / "mine.xspf").string());
        check(m.size() == 2 && fs::exists(m.at(0).path), "still works after moving the folder");
        // The way other players write them: comments, extensions, CDATA, plain spaces, a stream, an entry with no file.
        std::ofstream(dir / "moved" / "other.xspf") << "\xEF\xBB\xBF<?xml version='1.0'?><!-- <track> --><playlist version='1'>\r\n<title>My list</title><trackList>"
            "<track><location>a &amp; b/100% caf\xC3\xA9 #1.wav</location><title><![CDATA[R&B <3]]></title><creator>&#66;j&#xF6;rk</creator><duration>61500</duration>"
            "<extension application='x'><title>wrong</title><vlc:id>4</vlc:id></extension></track>"
            "<track><title>nothing</title></track><track><location>https://radio.example/live</location></track><track/>"
            "<track><location>\n   " << fileUri(two) << "\n  </location></track></trackList></playlist>";
        Playlist o;
        check(o.add((dir / "moved" / "other.xspf").string()) == 3, "reads another player's list: " + std::to_string(o.size()));
        check(fs::exists(o.at(0).path) && o.at(0).title == "R&B <3" && o.at(0).artist == "Bj\xC3\xB6rk" && o.at(0).seconds == 61.5, "with plain spaces, CDATA and codes");
        check(o.at(1).path == "https://radio.example/live" && o.at(2).path == two, "keeps a stream in its place");
        std::string why;
        check(!openDecoder(o.at(1).path, why) && why.find("stream") != std::string::npos, "and says it can't play one");
        o.save((dir / "moved" / "again.xspf").string());
        Playlist r;
        r.add((dir / "moved" / "again.xspf").string());
        check(r.size() == 3 && r.at(1).path == o.at(1).path, "without losing it when saving");
        check(o.name() == "My list" && r.name() == "My list", "keeps the list's own name");
        // The way Strawberry writes them.
        const fs::path sb = dir / "sb" / "lists";
        fs::create_directories(sb);
        const std::string cover = "<image>../../.var/app/covers/a%20b.jpg</image>";
        std::ofstream(sb / "s.xspf") << "<playlist version=\"1\"><title>Morning 01</title><trackList><track><location>/away/%281998%29 P%C3%A9n/08 - l%C3%A0.mp3</location>"
            "<title>L\xC3\xA0</title><trackNum>8</trackNum>" << cover << "</track></trackList></playlist>";
        Playlist s;
        s.add((sb / "s.xspf").string());
        check(fs::u8path(s.at(0).path).relative_path().generic_u8string() == "away/(1998) P\xC3\xA9n/08 - l\xC3\xA0.mp3", "finds names written half the web's way, even when they aren't there");
        check(!openDecoder(s.at(0).path, why) && why == kMissing, "and says they're missing");
        s.save((sb / "s2.xspf").string());
        std::ifstream back(sb / "s2.xspf");
        const std::string wrote((std::istreambuf_iterator<char>(back)), {});
        check(wrote.find("<title>Morning 01</title>") != std::string::npos && wrote.find("<trackNum>8</trackNum>") != std::string::npos && wrote.find(cover) != std::string::npos,
              "gives back the name, track number and cover it was given");
        s.save((sb / "s.m3u8").string());
        Playlist u;
        u.add((sb / "s.m3u8").string());
        check(u.name() == "Morning 01", "an M3U8 keeps the name too");
        u.add((dir / "moved" / "other.xspf").string());
        check(u.name() == "Morning 01" && u.size() == 4, "adding a second list doesn't rename the first");
        Playlist big, more;
        more.add((sb / "s.xspf").string());
        check(big.add(std::move(more)) == 1 && big.name() == "Morning 01" && more.empty(), "one list takes in another, name and all");
        big.add(std::move(u));
        check(big.size() == 5 && big.find(big.at(4).id) == 4 && big.find(big.at(0).id) == 0 && big.find(999) == -1 && big.at(1).id != big.at(0).id, "with ids that stay apart");
        std::ofstream(sb / "r.m3u8") << "#EXTM3U\n#EXTINF:1,Bj\xC3\xB6rk - J\xC3\xB3ga\n/m/a.mp3\n/m/a.mp3\n#EXTINF:2,D\xE2\x80\x99" "Angelo - Sm\xC3\xB8rrebr\xC3\xB8" "d\n/m/b.mp3\n/m/a.mp3\n/m/c.mp3\n/m/c.mp3\n/m/c.mp3\n";
        Playlist dup;
        dup.add((sb / "r.m3u8").string());
        check(find(dup, "joga BJORK") == std::vector<int>{0} && find(dup, "d'angelo") == std::vector<int>{2} && find(dup, "smorrebrod").size() == 1, "finds without the accents");
        check(find(dup, "c.mp3").size() == 3 && find(dup, "bjork angelo").empty() && find(dup, "  ").size() == 7, "every word counts, and none finds all");
        check(plain("\xD0\x9C\xD0\x98\xD0\xA0 \xCE\xA9 J\xCC\x81\xFF") == "\xD0\xBC\xD0\xB8\xD1\x80 \xCF\x89 j", "other alphabets, loose accents, and bytes that aren't text");
        const unsigned second = dup.at(1).id, later = dup.at(3).id;
        check(dup.repeats() == 3 && dup.clearRepeats(second) == 3 && dup.size() == 4 && dup.repeats() == 0, "clears songs listed twice running");
        check(dup.at(0).id == second && dup.at(2).id == later, "keeps the one playing, and one that comes back later");
        std::atomic<bool> enough{true};
        Playlist none;
        none.stopWhen(&enough);
        check(none.add(dir.string()) == 0, "stops looking when told");
        u.add((sb / "s.xspf").string());
        u.clear();
        check(u.name().empty(), "an emptied list has no name");
    }
    {   // tags
        const auto frame = [](const std::string& id, const std::string& body) {
            const uint32_t n = static_cast<uint32_t>(body.size());
            return id + std::string{static_cast<char>(n >> 24), static_cast<char>(n >> 16), static_cast<char>(n >> 8), static_cast<char>(n), 0, 0} + body;
        };
        const auto tagged = [&](const std::string& name, char version, const std::string& frames) {
            const uint32_t n = static_cast<uint32_t>(frames.size());
            const std::string f = (dir / name).string();
            std::ofstream(f, std::ios::binary) << "ID3" << version << '\0' << '\0' << static_cast<char>(n >> 21 & 127) << static_cast<char>(n >> 14 & 127)
                                               << static_cast<char>(n >> 7 & 127) << static_cast<char>(n & 127) << frames;
            return readTags(f);
        };
        using namespace std::string_literals;
        Tags t = tagged("t1.mp3", 3, frame("APIC", std::string(90000, 'x')) + frame("TIT2", "\x01\xFF\xFE" "C\0a\0f\0\xE9\0\x3D\xD8\x00\xDE"s) + frame("TPE1", "\0Bj\xF6rk\0"s) + frame("TALB", "\x03  Two\nlines "s));
        check(t.title == "Caf\xC3\xA9\xF0\x9F\x98\x80" && t.artist == "Bj\xC3\xB6rk" && t.album == "Two lines", "MP3 tags in every kind of text: " + t.title + "|" + t.artist + "|" + t.album);
        t = tagged("t2.mp3", 4, frame("TIT2", "\x03Song"s) + frame("TPE1", "\x03One\0Two\0"s));
        check(t.title == "Song" && t.artist == "One, Two", "several artists");
        t = tagged("t3.mp3", 3, frame("TIT2", "\0ok"s) + "TPE1\x7F\x7F\x7F\x7F\0\0"s);
        check(t.title == "ok" && t.artist.empty(), "a damaged tag");
        check(readTags(tone(dir / "t4.wav", 8000, 1, 10)).empty() && readTags((dir / "nowhere.mp3").string()).empty(), "no tags at all");
    }

    {                                            // JSON, for talking to modules
        Json j;
        check(readJson(" {\"do\":\"show\", \"lines\":[{\"at\":1.5e1,\"text\":\"caf\\u00e9 \\ud83c\\udfb5\"},\"two\"], \"x\":[null,true,false,-0.5]} ", j), "reads JSON");
        check(j.textOf("do") == "show" && j.get("lines")->list[0].get("at")->number == 15 && j.get("lines")->list[0].textOf("text") == "caf\xc3\xa9 \xf0\x9f\x8e\xb5", "and gets it right");
        for (const char* bad : {"", "{", "[1,]", "{\"a\"}", "nope", "\"open", "1 2", "[1e999]", "\"\\q\"", "\"\\u12\"", "+1", "\"a\nb\""}) check(!readJson(bad, j), std::string("refuses ") + bad);
        check(!readJson(std::string(100000, '['), j), "refuses JSON that's nested too deep");
        check(readJson("\"\\ud800\"", j) && j.text == "\xef\xbf\xbd", "half a character");
        const std::string odd = "a\"b\\c\n\x01 caf\xc3\xa9";
        check(readJson(quoted(odd), j) && j.text == odd, "quotes and back");
        check(quoted("caf\xe9.mp3") == "\"caf\\udce9.mp3\"" && quoted("\xed\xa0\x80") == "\"\\udced\\udca0\\udc80\"", "bytes that aren't UTF-8");
    }
    {                                            // the list, a page at a time, as a module hears it
        Playlist l;
        std::ofstream names(dir / "many.m3u8");
        for (int i = 0; i < 1100; ++i) { names << "song " << i << " \"x\".mp3\n"; }
        names.close();
        l.add((dir / "many.m3u8").u8string());
        for (int i = 0; i < l.size(); ++i) l.at(i).artist = "Me";
        Json j;
        size_t heard = 0;
        bool good = l.size() == 1100;
        for (double from = 0; good && from < 1100; from = static_cast<double>(heard)) {
            good = readJson(listLine(l, from), j) && j.get("songs") && !j.get("songs")->list.empty() && j.get("of")->number == 1100 && j.get("from")->number == from;
            if (good) for (const Json& s : j.get("songs")->list) good &= s.textOf("path") == l.at(static_cast<int>(heard++)).path && s.textOf("artist") == "Me";
        }
        check(good && heard == 1100, "the whole list, in pages");
        Json k;
        readJson(listLine(l, 0), j);
        readJson(listLine(l, 500), k);
        const std::string was = j.textOf("list");
        check(!was.empty() && k.textOf("list") == was, "the pages say they're of the same list");
        l.at(3).artist = "You";                  // more known about a song isn't another list
        readJson(listLine(l, 0), j);
        std::swap(l.at(0), l.at(1));
        readJson(listLine(l, 0), k);
        check(j.textOf("list") == was && k.textOf("list") != was, "and that it's another when the order changes");
        std::swap(l.at(0), l.at(1));
        check(readJson(listLine(l, 5000), j) && j.get("songs")->list.empty() && readJson(listLine(l, -3), j) && j.get("from")->number == 0, "past either end of it");
        check(readJson(listLine(Playlist(), 0), j) && j.get("songs")->list.empty(), "an empty list");
        for (int i = 0; i < l.size(); ++i) l.at(i).title = std::string(20000, 'x');
        check(listLine(l, 0).size() < (1 << 20), "long names don't make a page too long to send");
    }
#ifndef _WIN32
    {                                            // modules that are programs of their own
        const fs::path all = dir / "programs";
        const auto make = [&](const std::string& id, const std::string& run, const std::string& script) {
            fs::create_directories(all / id);
            std::ofstream(all / id / "module.txt") << "# one\nname = The " << id << "\nabout = a test\n" << (run.empty() ? "" : "run = " + run + "\n");
            std::ofstream(all / id / "go.sh") << script;
        };
        make("echo", "sh go.sh", "while read -r l; do echo \"$l\"; done; echo bye > ended\n");
        make("crash", "sh go.sh", "echo hello; exit 3\n");
        make("stubborn", "sh go.sh", "trap '' TERM HUP; while :; do sleep 0.05; done\n");
        make("deaf", "sh go.sh", "exec sleep 30\n");
        make("chatty", "sh go.sh", "while :; do echo on and on; done\n");
        make("endless", "sh go.sh", "exec tr '\\0' x < /dev/zero\n");
        make("it's $HOME; \"odd\"", "sh go.sh $HOME ;", "echo \"$1 $2\"; pwd\n");
        make("missing", "no-such-program-here", "");
        make("blank", "", "");
        fs::create_directories(all / "not-one");
        fs::create_directories(dir / "mine" / "echo");
        std::ofstream(dir / "mine" / "echo" / "module.txt") << "name = Mine\nrun = true\n";
        const auto found = findPrograms({all.u8string(), (dir / "nowhere").u8string()});
        check(found.size() == 9 && found[0].id == "blank" && found[0].name == "The blank" && !found[0].trouble.empty(), "finds modules by their folders");
        std::ofstream(dir / "mine" / "echo" / "module.txt") << "name = Mine\nrun = true\nsends = your secrets\nreaches = example.org\n";
        check(found[0].told().empty() && findPrograms({(dir / "mine").u8string()})[0].told() == "your secrets > example.org", "what a module says it sends");
        const auto mine = findPrograms({(dir / "mine").u8string(), all.u8string()});
        check(mine.size() == 9 && std::count_if(mine.begin(), mine.end(), [](const ProgramInfo& p) { return p.name == "Mine"; }) == 1
            && std::none_of(mine.begin(), mine.end(), [](const ProgramInfo& p) { return p.name == "The echo"; }), "yours come first");
        const auto named = [&](const std::string& id) { return *std::find_if(found.begin(), found.end(), [&](const ProgramInfo& p) { return p.id == id; }); };
        std::string why;
        std::vector<std::string> said;
        const auto hear = [&](const std::string& l) { said.push_back(l); };
        const auto until = [&](Program& p, const std::function<bool()>& done) {
            for (int i = 0; i < 500 && !done(); ++i) { if (!p.listen(hear)) return false; SDL_Delay(10); }
            return true;
        };
        const auto now = [] { return std::chrono::steady_clock::now(); };
        const auto took = [&](std::chrono::steady_clock::time_point from) { return std::chrono::duration<double>(now() - from).count(); };
        {
            Program p, q;                        // two at once: neither may keep the other's pipe open
            check(p.start(named("echo"), why) && q.start(named("deaf"), why), "starts: " + why);
            const std::string big(300000, 'y');  // more than a pipe holds
            p.send("one");
            p.send(big);
            p.send("three");
            until(p, [&] { return said.size() >= 3; });
            check(said == std::vector<std::string>{"one", big, "three"}, "says it back, whole and in order");
            const auto from = now();
            p.stop();
            check(took(from) < 0.35 && fs::exists(all / "echo" / "ended"), "ends by itself when kWomo hangs up, in its own folder");
        }
        said.clear();
        {
            Program p;
            const ProgramInfo odd = named("it's $HOME; \"odd\"");
            p.start(odd, why);
            until(p, [&] { return said.size() >= 2; });
            check(said.size() == 2 && said[0] == "$HOME ;" && fs::equivalent(fs::u8path(said[1]), fs::u8path(odd.folder)), "nothing in a name is read as shell");
        }
        said.clear();
        {
            Program p;
            check(p.start(named("crash"), why), "starts one that crashes");
            check(!until(p, [] { return false; }) && said == std::vector<std::string>{"hello"} && p.why() == "it stopped", "notices it has gone, and hears its last words");
            p.send("anyone?");                   // must not take the player down with it
        }
        {
            Program p;
            p.start(named("stubborn"), why);
            SDL_Delay(100);
            const auto from = now();
            p.stop();
            check(took(from) < 1.5, "one that won't leave is made to");
        }
        {
            Program p;
            p.start(named("deaf"), why);
            const auto from = now();
            for (int i = 0; i < 100; ++i) p.send(std::string(100000, 'z'));
            check(took(from) < 1 && !p.listen(hear) && p.why() == "it stopped listening", "never waits for one that isn't listening");
        }
        {
            Program p;
            p.start(named("chatty"), why);
            SDL_Delay(200);
            const auto from = now();
            check(p.listen([](const std::string&) {}) && took(from) < 0.5, "one that never shuts up doesn't hold up the player");
        }
        {
            Program p;
            p.start(named("endless"), why);
            check(!until(p, [] { return false; }) && p.why() == "it said too much at once", "a line with no end is cut off");
        }
        Program p;
        check(!p.start(named("missing"), why) && why == "it needs no-such-program-here", "says what's missing: " + why);
        check(!p.start(named("blank"), why) && !p.listen(hear), "one with nothing to run");
    }
#endif

    {   // what an MP4 says about the padding round its sound
        const auto be = [](uint64_t v, int bytes) { std::string s; while (bytes--) s += static_cast<char>(v >> (8 * bytes)); return s; };
        const auto box = [&](const char* name, const std::string& in) { return be(in.size() + 8, 4) + name + in; };
        const std::string zero4(4, '\0');
        const auto mp4 = [&](const std::string& edits, const std::string& comment) {
            const std::string mvhd = box("mvhd", zero4 + be(0, 4) + be(0, 4) + be(1000, 4) + std::string(8, '\0'));
            const std::string mdhd = box("mdhd", zero4 + be(0, 4) + be(0, 4) + be(44100, 4) + std::string(8, '\0'));
            const std::string hdlr = box("hdlr", zero4 + zero4 + "soun" + std::string(13, '\0'));
            std::string trak = box("mdia", mdhd + hdlr);
            if (!edits.empty()) trak += box("edts", box("elst", edits));
            std::string moov = mvhd + box("trak", trak);
            if (!comment.empty())
                moov += box("udta", box("meta", zero4 + box("ilst", box("----", box("name", zero4 + "iTunSMPB") + box("data", be(1, 4) + zero4 + comment)))));
            const fs::path p = dir / "trim.m4a";
            std::ofstream(p, std::ios::binary) << box("ftyp", "M4A ") << box("mdat", std::string(100, 'x')) << box("moov", moov);
            std::FILE* f = std::fopen(p.string().c_str(), "rb");
            const Mp4Trim t = f ? readMp4Trim(f) : Mp4Trim{};
            if (f) std::fclose(f);
            return t;
        };
        const std::string one = zero4 + be(1, 4) + be(2000, 4) + be(1024, 4) + be(0x10000, 4);
        const std::string two = zero4 + be(2, 4) + be(1000, 4) + be(0, 4) + be(0x10000, 4) + be(1000, 4) + be(9999, 4) + be(0x10000, 4);
        Mp4Trim t = mp4(one, "");
        check(t.known && !t.fromComment && t.before == 1024 && t.length == 88200 && t.timescale == 44100, "reads an MP4's edit list");
        t = mp4(one, " 00000000 00000840 000001CA 0000000000015888 00000000");
        check(t.known && t.fromComment && t.before == 2112 && t.length == 88200, "iTunes' own note wins");
        check(!mp4("", "").known, "leaves a file that says nothing alone");
        check(!mp4(two, "").known, "and one that's really been edited");
        check(!mp4(one.substr(0, 10), "").known, "and a damaged one");
    }
    {   // A second launch hands over to the first
        std::error_code ec;
        const std::string at = (dir / "meet").string();
        fs::create_directories(at, ec);
#ifdef _WIN32
        const std::string where = "kwomo-test-" + std::to_string(std::rand());
#else
        const std::string where = at;
#endif
        std::mutex lock;
        std::vector<std::vector<std::string>> got;
        {
            Instance one;
            check(one.claim(where, {}) == Instance::First, "the first one in listens");
            one.listen([&](std::vector<std::string> f) { std::lock_guard<std::mutex> l(lock); got.push_back(std::move(f)); });
            Instance two, three;
            const std::vector<std::string> files{"/a b/one.mp3", "/c\nd/l\xC3\xB6.xspf"};
            check(two.claim(where, files) == Instance::Handed, "the second hands its files over");
            check(three.claim(where, {}) == Instance::Handed, "and one with nothing to open just knocks");
            std::lock_guard<std::mutex> l(lock);
            check(got.size() == 2 && got[0] == files && got[1].empty(), "they arrive as sent");
        }
        Instance after;
        check(after.claim(where, {}) == Instance::First, "once it has gone, the next is first again");
    }
    {   // Being the default player
        using namespace defaults;
        std::map<std::string, std::string> before;
        const std::string was = "# mine\n[Added Associations]\naudio/mpeg=vlc.desktop;\n\n[Default Applications]\ntext/plain=ed.desktop\naudio/mpeg=vlc.desktop;\n"
                                "[Removed Associations]\naudio/flac=org.uncletallest.kwomo.desktop;x.desktop;\n";
        check(!defaults::ours(was, Songs) && !defaults::ours(std::string(), Songs), "isn't the default until it is");
        const std::string on = take(was, Songs, before);
        check(defaults::ours(on, Songs) && !defaults::ours(on, Playlists), "takes songs, not playlists");
        check(on.find("text/plain=ed.desktop\n") != std::string::npos && on.find("[Added Associations]\naudio/mpeg=vlc.desktop;\n") != std::string::npos
              && on.find("audio/flac=x.desktop;\n") != std::string::npos, "leaves the rest alone");
        check(take(on, Songs, before) == on && before["audio/mpeg"] == "vlc.desktop;", "taking twice doesn't forget what was there");
        const std::string off = giveBack(on, Songs, before);
        check(!defaults::ours(off, Songs) && off.find("[Default Applications]\ntext/plain=ed.desktop\naudio/mpeg=vlc.desktop;\n") != std::string::npos
              && off.find("audio/wav=") == std::string::npos && before.empty(), "puts back what was there");
        std::string changed = take("", Playlists, before);
        const size_t p = changed.find("audio/mpegurl=");
        changed.replace(p, changed.find('\n', p) - p, "audio/mpegurl=other.desktop;");
        check(giveBack(changed, Playlists, before).find("audio/mpegurl=other.desktop;") != std::string::npos, "leaves a later choice alone");
    }
    if (argc > 1) {                              // real music
        Playlist p;
        p.add(argv[1]);
        for (const Track& t : p.tracks()) {
            std::string why;
            const auto start = std::chrono::steady_clock::now();
            const auto ms = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(); };
            auto d = openDecoder(t.path, why);
            check(d != nullptr, t.title + ": " + why);
            if (!d) continue;
            const double open = ms();
            const Format f = d->format();
            uint64_t n = 0, got;
            std::vector<float> b(8192 * static_cast<size_t>(f.channels));
            while ((got = d->read(b.data(), 8192))) n += got;
            const double all = ms();
            const Tags g = readTags(t.path);
            if (!g.empty()) std::printf("%s / %s / %s\n", g.title.c_str(), g.artist.c_str(), g.album.c_str());
            d->seek(f.frames / 2);
            const double jump = ms() - all;
            std::printf("%s\n    %s %d Hz %d ch, %.3f s, opens in %.0f ms, decodes at %.0fx, jumps in %.0f ms\n", t.title.c_str(), f.name.c_str(),
                        f.rate, f.channels, static_cast<double>(f.frames) / f.rate, open, static_cast<double>(n) / f.rate * 1000 / (all - open), jump);
            check(n == f.frames, t.title + ": says " + std::to_string(f.frames) + " frames, has " + std::to_string(n));
        }
    }
#if !defined(_WIN32) && !defined(__APPLE__) && !defined(__HAIKU__)
    {   // settings and the last list: new places for new people, old ones until they're moved
        const fs::path top = fs::absolute(dir) / "xdg";
        const std::string data = (top / "data").string() + "/", config = (top / "config").string();
        fs::create_directories(top / "data");
        setenv("XDG_CONFIG_HOME", config.c_str(), 1);
        const auto where = [&] { return defaults::userFile(defaults::Config, "settings", data); };
        check(where() == config + "/kwomo/settings", "new settings go with configuration");
        std::ofstream(data + "settings") << "volume=1\n";
        check(where() == data + "settings", "old settings are used until moved");
        fs::create_directories(top / "config" / "kwomo");
        std::ofstream(config + "/kwomo/settings") << "volume=0\n";
        check(where() == config + "/kwomo/settings", "moved settings win");
        check(!defaults::oldFiles(data), "nothing is moved over what's there");
        fs::remove(config + "/kwomo/settings");
        std::string why;
        check(defaults::oldFiles(data) && defaults::moveOldFiles(data, why), "old settings move: " + why);
        check(fs::exists(config + "/kwomo/settings") && !fs::exists(data + "settings") && !defaults::oldFiles(data), "moved, once");
        unsetenv("XDG_CONFIG_HOME");
    }
#endif
    std::error_code left;
    fs::remove_all(dir, left);                   // Windows won't delete a module while it's loaded
    std::printf("%d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
