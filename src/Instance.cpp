#include "Instance.h"

#include <cstdint>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace kwomo {

namespace {

constexpr uint32_t kMost = 4 * 1024 * 1024;

// Four bytes of length, then each path with a zero after it.
std::string pack(const std::vector<std::string>& files) {
    std::string body;
    for (const auto& f : files) { body += f; body += '\0'; }
    const uint32_t n = static_cast<uint32_t>(body.size());
    return std::string(reinterpret_cast<const char*>(&n), 4) + body;
}

std::vector<std::string> unpack(const std::string& body) {
    std::vector<std::string> files;
    for (size_t at = 0, end; (end = body.find('\0', at)) != std::string::npos; at = end + 1) files.push_back(body.substr(at, end - at));
    return files;
}

} // namespace

#ifdef _WIN32

namespace {

std::wstring wide(const std::string& s) {
    std::wstring w(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], static_cast<int>(w.size()));
    return w;
}

bool readAll(HANDLE h, void* out, size_t n) {
    for (char* p = static_cast<char*>(out); n;) {
        DWORD got = 0;
        if (!ReadFile(h, p, static_cast<DWORD>(n), &got, nullptr) || !got) return false;
        p += got; n -= got;
    }
    return true;
}

bool writeAll(HANDLE h, const std::string& s) {
    DWORD put = 0;
    return WriteFile(h, s.data(), static_cast<DWORD>(s.size()), &put, nullptr) && put == s.size();
}

} // namespace

Instance::Claim Instance::claim(const std::string& where, const std::vector<std::string>& files) {
    name_ = L"\\\\.\\pipe\\" + wide(where);
    const HANDLE h = CreateNamedPipeW(name_.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                      PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 16, 65536, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) { pipe_ = h; return First; }
    for (int tries = 0; tries < 50; ++tries) {
        const HANDLE to = CreateFileW(name_.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (to == INVALID_HANDLE_VALUE) { if (!WaitNamedPipeW(name_.c_str(), 200)) Sleep(100); continue; }
        ULONG them = 0;
        if (GetNamedPipeServerProcessId(to, &them)) AllowSetForegroundWindow(them);      // so it may come forward
        char ok = 0;
        const bool took = writeAll(to, pack(files)) && readAll(to, &ok, 1);
        CloseHandle(to);
        return took ? Handed : Alone;
    }
    return Alone;
}

void Instance::listen(std::function<void(std::vector<std::string>)> got) {
    if (!pipe_ || thread_.joinable()) return;
    thread_ = std::thread([this, got = std::move(got)] {
        const HANDLE h = pipe_;
        while (!stop_) {
            if (!ConnectNamedPipe(h, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) { Sleep(100); DisconnectNamedPipe(h); continue; }
            uint32_t n = 0;
            if (!stop_ && readAll(h, &n, 4) && n <= kMost) {
                std::string body(n, '\0');
                if (!n || readAll(h, &body[0], n)) {
                    got(unpack(body));
                    writeAll(h, "k");
                    FlushFileBuffers(h);
                }
            }
            DisconnectNamedPipe(h);
        }
    });
}

void Instance::stop() {
    stop_ = true;
    if (thread_.joinable()) {                    // knock, so it stops waiting
        const HANDLE to = CreateFileW(name_.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (to != INVALID_HANDLE_VALUE) CloseHandle(to);
        else CancelSynchronousIo(reinterpret_cast<HANDLE>(thread_.native_handle()));
        thread_.join();
    }
    if (pipe_) CloseHandle(pipe_);
    pipe_ = nullptr;
}

#else

namespace {

#ifdef MSG_NOSIGNAL
constexpr int kQuietly = MSG_NOSIGNAL;
#else
constexpr int kQuietly = 0;
#endif

void patience(int fd, int seconds) {
    const timeval t{seconds, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t);
}

bool readAll(int fd, void* out, size_t n) {
    for (char* p = static_cast<char*>(out); n;) {
        const ssize_t got = recv(fd, p, n, 0);
        if (got <= 0) { if (got < 0 && errno == EINTR) continue; return false; }
        p += got; n -= static_cast<size_t>(got);
    }
    return true;
}

bool writeAll(int fd, const std::string& s) {
    for (size_t at = 0; at < s.size();) {
        const ssize_t put = send(fd, s.data() + at, s.size() - at, kQuietly);
        if (put < 0) { if (errno == EINTR) continue; return false; }
        at += static_cast<size_t>(put);
    }
    return true;
}

// Modules are programs of their own: they mustn't hold on to any of this.
int ours(int fd) { if (fd >= 0) fcntl(fd, F_SETFD, FD_CLOEXEC); return fd; }

} // namespace

Instance::Claim Instance::claim(const std::string& where, const std::vector<std::string>& files) {
    std::string dir = where;
    if (!dir.empty() && dir.back() != '/') dir += '/';
    sockaddr_un at{};
    at.sun_family = AF_UNIX;
    const std::string path = dir + "kwomo.sock";
    if (dir.empty() || path.size() >= sizeof at.sun_path) return Alone;
    std::memcpy(at.sun_path, path.c_str(), path.size() + 1);
    const auto* address = reinterpret_cast<const sockaddr*>(&at);

    // Whoever holds the lock is the one that listens. The system lets go of it however that one ends.
    lock_ = ours(open((dir + "kwomo.lock").c_str(), O_CREAT | O_RDWR, 0600));
    if (lock_ < 0) return Alone;
    if (flock(lock_, LOCK_EX | LOCK_NB) == 0) {
        unlink(path.c_str());
        socket_ = ours(socket(AF_UNIX, SOCK_STREAM, 0));
        if (socket_ < 0 || bind(socket_, address, sizeof at) || ::listen(socket_, 16) || pipe(wake_)) { stop(); return Alone; }
        ours(wake_[0]); ours(wake_[1]);
        path_ = path;
        return First;
    }
    close(lock_);
    lock_ = -1;
    for (int tries = 0; tries < 20; ++tries) {
        const int to = ours(socket(AF_UNIX, SOCK_STREAM, 0));
        if (to < 0) return Alone;
        if (connect(to, address, sizeof at) == 0) {
            patience(to, 10);                    // it may still be starting
            char ok = 0;
            const bool took = writeAll(to, pack(files)) && readAll(to, &ok, 1);
            close(to);
            return took ? Handed : Alone;
        }
        close(to);
        usleep(100000);                          // it has the lock but isn't listening yet
    }
    return Alone;
}

void Instance::listen(std::function<void(std::vector<std::string>)> got) {
    if (socket_ < 0 || thread_.joinable()) return;
    thread_ = std::thread([this, got = std::move(got)] {
        while (!stop_) {
            pollfd wait[2] = {{socket_, POLLIN, 0}, {wake_[0], POLLIN, 0}};
            if (poll(wait, 2, -1) < 0 && errno != EINTR) return;
            if (stop_ || wait[1].revents) return;
            if (!(wait[0].revents & POLLIN)) continue;
            const int from = ours(accept(socket_, nullptr, nullptr));
            if (from < 0) continue;
            patience(from, 2);
            uint32_t n = 0;
            if (readAll(from, &n, 4) && n <= kMost) {
                std::string body(n, '\0');
                if (!n || readAll(from, &body[0], n)) { got(unpack(body)); writeAll(from, "k"); }
            }
            close(from);
        }
    });
}

void Instance::stop() {
    stop_ = true;
    if (thread_.joinable()) {
        const ssize_t put = write(wake_[1], "x", 1);
        (void)put;
        thread_.join();
    }
    if (!path_.empty()) unlink(path_.c_str());
    for (int* fd : {&socket_, &wake_[0], &wake_[1], &lock_}) { if (*fd >= 0) close(*fd); *fd = -1; }
    path_.clear();
}

#endif

} // namespace kwomo
