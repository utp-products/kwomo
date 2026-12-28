// Asks the Windows module what it makes of some files, so its trimming can be checked on a real Windows:
//     mfcheck windows.dll file.m4a ...
// It says where a file's first loud frame comes out, trimmed and not, and how far off jumps land.

#include "../include/kwomo_module.h"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

static std::string utf8(const wchar_t* w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n : 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    s.resize(n > 0 ? n - 1 : 0);
    return s;
}

// The first frame louder than a quarter, from where the reading starts.
static long long burst(const kwomo_decoder* d, void* f, int channels, unsigned long long* total) {
    std::vector<float> b(4096 * channels);
    long long at = 0, found = -1;
    for (uint64_t n; (n = d->read(f, b.data(), 4096)) > 0; at += n)
        for (uint64_t i = 0; found < 0 && i < n; ++i)
            if (std::fabs(b[i * channels]) > 0.25f) found = at + i;
    if (total) *total = at;
    return found;
}

// Jumps to several places and finds where the sound really came from, by matching it against a read straight through.
// Only a long file with a varied sound, such as noise, can show anything.
static void jumps(const kwomo_decoder* d, const char* path) {
    kwomo_format fmt{};
    char why[200] = "";
    void* f = d->open(path, &fmt, why, sizeof why);
    if (!f) return;
    const int c = fmt.channels;
    std::vector<float> all, b(4096 * c);
    for (uint64_t n; (n = d->read(f, b.data(), 4096)) > 0;) for (uint64_t k = 0; k < n; ++k) all.push_back(b[k * c]);
    const long long size = static_cast<long long>(all.size());
    for (const long long to : {44100LL, 233731LL, 544000LL, 800000LL, 100000LL}) {
        if (to + 4096 > size) continue;
        std::vector<float> got(4096 * c, 0.f);
        uint64_t have = 0;
        const bool ok = d->seek(f, to);
        for (uint64_t n; ok && have < 4096 && (n = d->read(f, got.data() + have * c, 4096 - have)) > 0;) have += n;
        double best = -2;
        long long where = 0;
        for (long long at = to - 30000; at <= to + 30000; ++at) {
            if (at < 0 || at + 4096 > size) continue;
            double xy = 0, xx = 0, yy = 0;
            for (int k = 1024; k < 4096; ++k) { const double x = got[k * c], y = all[at + k]; xy += x * y; xx += x * x; yy += y * y; }
            const double s = xx > 0 && yy > 0 ? xy / std::sqrt(xx * yy) : 0;
            if (s > best) { best = s; where = at; }
        }
        if (!ok) std::printf("  jump to %lld failed\n", to);
        else std::printf("  jump to %lld: %+lld frames off (match %.3f)\n", to, where - to, best);
    }
    d->close(f);
}

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);             // so what was said survives a crash
    if (argc < 3) { std::puts("mfcheck windows.dll file ..."); return 2; }
    const HMODULE lib = LoadLibraryW(argv[1]);
    const auto entry = lib ? reinterpret_cast<const kwomo_module_info* (*)()>(reinterpret_cast<void*>(GetProcAddress(lib, "kwomo_module"))) : nullptr;
    if (!entry) { std::printf("the module won't load (%lu)\n", GetLastError()); return 1; }
    const kwomo_decoder* d = entry()->decoder;
    for (int i = 2; i < argc; ++i) {
        const std::string path = utf8(argv[i]);
        std::printf("%s\n", path.c_str());
        for (int raw = 1; raw >= 0; --raw) {
            SetEnvironmentVariableW(L"KWOMO_MF_RAW", raw ? L"1" : nullptr);
            kwomo_format fmt{};
            char why[200] = "";
            void* f = d->open(path.c_str(), &fmt, why, sizeof why);
            if (!f) { std::printf("  %s: %s\n", raw ? "raw    " : "trimmed", why); continue; }
            unsigned long long total = 0;
            const long long at = burst(d, f, fmt.channels, &total);
            std::printf("  %s: %s %d Hz %d ch, says %llu frames, gives %llu, burst at %lld", raw ? "raw    " : "trimmed", fmt.name, fmt.rate,
                        fmt.channels, static_cast<unsigned long long>(fmt.frames), total, at);
            std::puts("");
            d->close(f);
            if (!raw) jumps(d, path.c_str());
        }
        kwomo_tags t{};
        if (d->tags && d->tags(path.c_str(), &t)) std::printf("  tags: %s / %s / %s\n", t.artist, t.title, t.album);
    }
    return 0;
}
