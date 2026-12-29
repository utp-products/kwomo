#pragma once
// One kWomo at a time: a second launch hands what it was given to the one that's running, and leaves.

#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace kwomo {

class Instance {
public:
    enum Claim { First,                          // nobody else is running: listen() for later ones
                 Handed,                         // another one took the files
                 Alone };                        // couldn't tell or couldn't reach it: carry on as usual

    Instance() = default;
    Instance(const Instance&) = delete;
    Instance& operator=(const Instance&) = delete;
    ~Instance() { stop(); }

    // where: a folder only you can write to (on Windows, part of the pipe's name). files: full paths.
    Claim claim(const std::string& where, const std::vector<std::string>& files);
    void listen(std::function<void(std::vector<std::string>)> got);      // called from another thread
    void stop();

private:
    std::thread thread_;
    std::atomic<bool> stop_{false};
#ifdef _WIN32
    void* pipe_ = nullptr;
    std::wstring name_;
#else
    int lock_ = -1, socket_ = -1, wake_[2] = {-1, -1};
    std::string path_;
#endif
};

} // namespace kwomo
