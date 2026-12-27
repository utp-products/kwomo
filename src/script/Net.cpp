#include "Net.h"

#include <algorithm>
#include <cstdlib>
#include <cwchar>

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#elif defined(KWOMO_CURL)
#include <curl/curl.h>
#endif

namespace kwomo {

#ifdef _WIN32
namespace {
std::wstring wide(const std::string& s) {        // only ever plain ASCII here
    return std::wstring(s.begin(), s.end());
}
struct Handle {
    HINTERNET h;
    ~Handle() { if (h) WinHttpCloseHandle(h); }
    operator HINTERNET() const { return h; }
};
} // namespace

Page getPage(const std::string& host, const std::string& rest, const std::string& agent, size_t most) {
    Page p;
    const auto fail = [&] {
        const DWORD e = GetLastError();
        p.status = 0;
        p.why = e == ERROR_WINHTTP_NAME_NOT_RESOLVED ? "can't find " + host : e == ERROR_WINHTTP_TIMEOUT ? host + " took too long"
            : e == ERROR_WINHTTP_SECURE_FAILURE ? host + " can't prove who it is" : "can't reach " + host + " (" + std::to_string(e) + ")";
        return p;
    };
    const Handle all{WinHttpOpen(wide(agent).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!all) return fail();
    WinHttpSetTimeouts(all, 15000, 15000, 15000, 30000);
#ifdef KWOMO_SCRIPT_TEST
    const char* site = std::getenv("KWOMO_TEST_SITE");        // a port on this computer
    const Handle to{WinHttpConnect(all, L"127.0.0.1", static_cast<INTERNET_PORT>(std::atoi(site ? site : "1")), 0)};
    const DWORD how = 0;
#else
    const Handle to{WinHttpConnect(all, wide(host).c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0)};
    const DWORD how = WINHTTP_FLAG_SECURE;
#endif
    if (!to) return fail();
    const Handle ask{WinHttpOpenRequest(to, L"GET", wide(rest).c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, how | WINHTTP_FLAG_ESCAPE_DISABLE | WINHTTP_FLAG_ESCAPE_DISABLE_QUERY)};
    if (!ask) return fail();
    DWORD no = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    if (!WinHttpSetOption(ask, WINHTTP_OPTION_DISABLE_FEATURE, &no, sizeof no)) return fail();
    if (!WinHttpSendRequest(ask, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(ask, nullptr)) return fail();
    const auto number = [&](DWORD which, DWORD& n) {
        DWORD size = sizeof n;
        return WinHttpQueryHeaders(ask, which | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &n, &size, WINHTTP_NO_HEADER_INDEX) != 0;
    };
    DWORD status = 0;
    if (!number(WINHTTP_QUERY_STATUS_CODE, status)) return fail();
    wchar_t hold[64] = {};                       // as text: asking for this one as a number worked in Wine but not in Windows
    DWORD size = sizeof hold - sizeof *hold;
    if (WinHttpQueryHeaders(ask, WINHTTP_QUERY_CUSTOM, L"Retry-After", hold, &size, WINHTTP_NO_HEADER_INDEX)) p.wait = std::max(0L, std::wcstol(hold, nullptr, 10));
    char b[16384];
    const ULONGLONG until = GetTickCount64() + 30000;
    for (DWORD n = 0;; p.body.append(b, n)) {
        if (!WinHttpReadData(ask, b, sizeof b, &n)) return fail();
        if (!n) break;
        if (p.body.size() + n > most) { p.why = host + " sent too much"; return p; }
        if (GetTickCount64() > until) { p.why = host + " took too long"; return p; }
    }
    p.status = static_cast<int>(status);
    return p;
}

#elif defined(KWOMO_CURL)

namespace {
struct Room { std::string* to; size_t most; };
size_t take(char* b, size_t one, size_t n, void* room) {
    Room& r = *static_cast<Room*>(room);
    if (r.to->size() + one * n > r.most) return 0;       // which makes curl give up
    r.to->append(b, one * n);
    return one * n;
}
} // namespace

Page getPage(const std::string& host, const std::string& rest, const std::string& agent, size_t most) {
    Page p;
    static CURL* const c = curl_easy_init();             // kept, so the next question can use the same connection
    if (!c) { p.why = "can't go online"; return p; }
    curl_easy_reset(c);
    Room room{&p.body, most};
#ifdef KWOMO_SCRIPT_TEST
    const char* site = std::getenv("KWOMO_TEST_SITE");        // a port on this computer
    curl_easy_setopt(c, CURLOPT_URL, ("http://127.0.0.1:" + std::string(site ? site : "1") + rest).c_str());
    curl_easy_setopt(c, CURLOPT_PROXY, "");
#else
    curl_easy_setopt(c, CURLOPT_URL, ("https://" + host + rest).c_str());
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
#else
    curl_easy_setopt(c, CURLOPT_PROTOCOLS, CURLPROTO_HTTPS);
#endif
#endif
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, agent.c_str());
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, take);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &room);
    const CURLcode went = curl_easy_perform(c);
    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    if (went != CURLE_OK) {
        p.why = went == CURLE_WRITE_ERROR ? host + " sent too much" : went == CURLE_COULDNT_RESOLVE_HOST ? "can't find " + host
            : went == CURLE_OPERATION_TIMEDOUT ? host + " took too long" : "can't reach " + host + ": " + curl_easy_strerror(went);
        return p;
    }
    p.status = static_cast<int>(status);
#if LIBCURL_VERSION_NUM >= 0x074200
    curl_off_t hold = 0;
    if (curl_easy_getinfo(c, CURLINFO_RETRY_AFTER, &hold) == CURLE_OK) p.wait = static_cast<double>(std::max<curl_off_t>(0, hold));
#endif
    return p;
}

#else
Page getPage(const std::string&, const std::string&, const std::string&, size_t) {
    Page p;
    p.why = "this kWomo was built without libcurl, so its modules can't go online";
    return p;
}
#endif

} // namespace kwomo
