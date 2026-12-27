#pragma once
// Gets one page over HTTPS. Linux and BSD use libcurl for it, Windows its own WinHTTP.

#include <string>

namespace kwomo {

struct Page {
    int status = 0;                              // 0: it never got there, and why says why
    std::string body, why;
    double wait = 0;                             // seconds the site asked us to stay away
};

// Never follows the site to another address, never sends cookies, and stops at `most` bytes or 30 seconds.
Page getPage(const std::string& host, const std::string& rest, const std::string& agent, size_t most);

} // namespace kwomo
