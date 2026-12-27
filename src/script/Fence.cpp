#include "Fence.h"

#include <cstdint>
#include <cstdlib>

#if defined(__linux__) && __has_include(<linux/landlock.h>)
#include <fcntl.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

namespace kwomo {

#if defined(__linux__) && __has_include(<linux/landlock.h>) && defined(SYS_landlock_create_ruleset)

// Written out here, because the headers on the computer that builds this can be older than the system that runs it.
bool fence(const std::string& own, bool online) {
    struct { uint64_t files, net; } rules{};
    struct __attribute__((packed)) { uint64_t allow; int32_t folder; } mine{};
    struct { uint64_t allow, port; } door{};
    const auto know = syscall(SYS_landlock_create_ruleset, nullptr, 0, 1);
    if (know < 1) return false;
    enum : uint64_t { Execute = 1, Write = 2, RemoveDir = 1 << 4, RemoveFile = 1 << 5, MakeDir = 1 << 7, MakeFile = 1 << 8, MakeAll = 127 << 6, Refer = 1 << 13, Truncate = 1 << 14, Connect = 2 };
    rules.files = Execute | Write | RemoveDir | RemoveFile | MakeAll | (know >= 2 ? uint64_t{Refer} : 0) | (know >= 3 ? uint64_t{Truncate} : 0);
    const bool proxy = std::getenv("https_proxy") || std::getenv("HTTPS_PROXY") || std::getenv("all_proxy") || std::getenv("ALL_PROXY");   // could be on any port
    if (know >= 4 && !(online && proxy)) rules.net = Connect;
    const int set = static_cast<int>(syscall(SYS_landlock_create_ruleset, &rules, know >= 4 ? 16 : 8, 0));
    if (set < 0) return false;
    mine.allow = (Write | RemoveFile | MakeDir | MakeFile | Truncate) & rules.files;
    mine.folder = own.empty() ? -1 : open(own.c_str(), O_PATH | O_CLOEXEC);
    if (mine.folder >= 0) { syscall(SYS_landlock_add_rule, set, 1, &mine, 0); close(mine.folder); }
    if (rules.net && online) {
        door.allow = Connect;
#ifdef KWOMO_SCRIPT_TEST
        const char* site = std::getenv("KWOMO_TEST_SITE");
        door.port = static_cast<uint64_t>(std::atoi(site ? site : "1"));
        syscall(SYS_landlock_add_rule, set, 2, &door, 0);
#endif
        for (const uint64_t port : {443, 53}) { door.port = port; syscall(SYS_landlock_add_rule, set, 2, &door, 0); }    // the web, and looking up names
    }
    const bool up = !prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) && !syscall(SYS_landlock_restrict_self, set, 0);
    close(set);
    return up;
}

#elif defined(_WIN32)

bool fence(const std::string&, bool) {
    const HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (!job) return false;
    JOBOBJECT_BASIC_LIMIT_INFORMATION l{};
    l.LimitFlags = JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    l.ActiveProcessLimit = 1;
    return SetInformationJobObject(job, JobObjectBasicLimitInformation, &l, sizeof l) && AssignProcessToJobObject(job, GetCurrentProcess());     // the handle stays open, and so does the limit
}

#else
bool fence(const std::string&, bool) { return false; }
#endif

} // namespace kwomo
