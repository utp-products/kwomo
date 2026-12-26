#pragma once
// A file open for reading. Paths are UTF-8 everywhere in kWomo; this is where that meets the system.

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>

namespace kwomo {

struct File {
    std::FILE* f = nullptr;
    uint64_t taken = 0;                          // bytes read so far

    File() = default;
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    ~File() { if (f) std::fclose(f); }
    bool open(const std::string& path) {
#ifdef _WIN32
        f = _wfopen(std::filesystem::u8path(path).c_str(), L"rb");
#else
        f = std::fopen(path.c_str(), "rb");
#endif
        return f != nullptr;
    }
    size_t read(void* out, size_t n) { n = std::fread(out, 1, n, f); taken += n; return n; }
    bool seek(int64_t offset, int whence = SEEK_SET) {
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

} // namespace kwomo
