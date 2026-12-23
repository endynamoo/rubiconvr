#pragma once

// The network behind Update.h: Windows' own https (WinHTTP), GET only, to GitHub's hosts only (update::HostAllowed), each
// redirect looked at. What is sent: the address and the program's name (kUserAgent). No cookie, no token, nothing of the player.

#include <string>

#include "launcher/Update.h"

namespace rv::update {

class WinHttp final : public Http {
public:
    explicit WinHttp(const wchar_t* agent = kUserAgent) : agent_(agent) {}
    bool Get(const std::string& host, const std::string& path, size_t limit, std::string* body, std::string* error,
             bool (*progress)(void*, size_t, size_t) = nullptr, void* context = nullptr) override;

private:
    const wchar_t* agent_;
};

}  // namespace rv::update
