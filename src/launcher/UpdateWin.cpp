// The network behind Update.h (UpdateWin.h). Adapted from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// src/launcher/InstallerWin.h at commit b6a942f47.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "launcher/UpdateWin.h"

#include <windows.h>

#include <winhttp.h>

#include <cstdio>
#include <vector>

namespace rv::update {
namespace {

struct Handle {
    HINTERNET h = nullptr;
    explicit Handle(HINTERNET handle) : h(handle) {}
    ~Handle() {
        if (h) WinHttpCloseHandle(h);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    explicit operator bool() const { return h != nullptr; }
};

bool Fail(std::string* error, const char* what, DWORD code) {
    char text[160];
    std::snprintf(text, sizeof(text), "%s (error %lu)", what, code);
    *error = text;
    return false;
}

struct Answer {
    int status = 0;
    std::string location;  // for a redirect
};

bool Once(HINTERNET session, const std::string& host, const std::string& path, size_t limit, std::string* body, std::string* error,
          bool (*progress)(void*, size_t, size_t), void* context, Answer* answer) {
    const Handle connect(WinHttpConnect(session, install::WidenAscii(host).c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connect) return Fail(error, "could not reach GitHub", GetLastError());
    const Handle request(WinHttpOpenRequest(connect.h, L"GET", install::WidenAscii(path).c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            WINHTTP_FLAG_SECURE));
    if (!request) return Fail(error, "could not ask GitHub", GetLastError());
    DWORD off = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    WinHttpSetOption(request.h, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off));
    const wchar_t* headers = host == kApiHost ? L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n" : L"Accept: */*\r\n";
    if (!WinHttpSendRequest(request.h, headers, static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(request.h, nullptr)) {
        return Fail(error, "no answer from GitHub (offline?)", GetLastError());
    }
    DWORD code = 0, size = sizeof(code);
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &size, WINHTTP_NO_HEADER_INDEX);
    answer->status = static_cast<int>(code);
    if (code >= 300 && code <= 399) {
        wchar_t where[4096]{};
        DWORD bytes = sizeof(where);
        if (WinHttpQueryHeaders(request.h, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, where, &bytes, WINHTTP_NO_HEADER_INDEX)) {
            answer->location = install::NarrowAscii(where);
        }
        *error = "a redirect without a place";
        return false;
    }
    if (code != 200) {
        *error = code == 403 || code == 429 ? "GitHub's limit for questions was reached (try again in an hour)" : "GitHub answered HTTP " + std::to_string(code);
        return false;
    }
    DWORD length = 0;
    size = sizeof(length);
    const bool known = WinHttpQueryHeaders(request.h, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &length, &size,
                                           WINHTTP_NO_HEADER_INDEX) != FALSE;
    std::vector<char> buffer(64 * 1024);
    for (;;) {
        DWORD read = 0;
        if (!WinHttpReadData(request.h, buffer.data(), static_cast<DWORD>(buffer.size()), &read)) return Fail(error, "the download stopped", GetLastError());
        if (read == 0) break;
        if (body->size() + read > limit) {
            *error = "the answer is larger than allowed";
            return false;
        }
        body->append(buffer.data(), read);
        if (progress && !progress(context, body->size(), known ? length : 0)) {
            *error = "stopped";
            return false;
        }
    }
    if (known && body->size() != length) {
        *error = "the download was cut short";
        return false;
    }
    return true;
}

}  // namespace

bool WinHttp::Get(const std::string& hostIn, const std::string& pathIn, size_t limit, std::string* body, std::string* error,
                  bool (*progress)(void*, size_t, size_t), void* context) {
    body->clear();
    error->clear();
    // The proxy as Windows has it set.
    const Handle session(WinHttpOpen(agent_, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) return Fail(error, "the network could not be opened", GetLastError());
    WinHttpSetTimeouts(session.h, 10000, 10000, 20000, 30000);
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(session.h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {  // an older Windows 10
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(session.h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }
    std::string host = hostIn, path = pathIn;
    for (int hop = 0; hop < 6; ++hop) {
        if (!HostAllowed(host)) {
            *error = "a redirect to " + host + ", which is not GitHub";
            break;
        }
        Answer answer;
        if (Once(session.h, host, path, limit, body, error, progress, context, &answer)) {
            error->clear();  // of the redirects before
            return true;
        }
        if (answer.status < 300 || answer.status > 399) break;
        host = HttpsHost(answer.location);
        if (host.empty()) {
            *error = "a redirect that is not https";
            break;
        }
        const size_t slash = answer.location.find('/', 8);
        path = slash == std::string::npos ? "/" : answer.location.substr(slash);
        *error = "too many redirects";
    }
    body->clear();
    return false;
}

}  // namespace rv::update
