// The log's line stamp, its files' names and the host's version text (src/common/LogFormat.h). Run:
//   build\bin\log_format_selftest.exe
#include <cstdio>
#include <cstring>
#include <string>

#include "common/LogFormat.h"

using namespace rv::logformat;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
}  // namespace

int main() {
    char out[64];
    size_t n = Stamp(out, sizeof(out), 9, 5, 7, 42, "loader: attached");
    Check(std::strcmp(out, "[09:05:07.042] loader: attached\n") == 0, "a line: zero-padded stamp, text, newline");
    Check(n == std::strlen(out), "the length returned is the text's");

    n = Stamp(out, sizeof(out), 23, 59, 59, 999, nullptr);
    Check(std::strcmp(out, "[23:59:59.999] \n") == 0, "no text: the stamp alone");

    char small[8];
    n = Stamp(small, sizeof(small), 1, 2, 3, 4, "long text");
    Check(n == sizeof(small) - 1 && small[n] == '\0', "a full buffer: cut, ended, length size - 1");
    Check(Stamp(small, 0, 1, 2, 3, 4, "x") == 0, "no room: nothing");

    Check(Path(L"C:\\Game\\", 0) == L"C:\\Game\\rubiconvr.log", "the current log's name");
    Check(Path(L"C:\\Game\\", 1) == L"C:\\Game\\rubiconvr.1.log", "the first earlier log");
    Check(Path(L"C:\\Game\\", kHistory) == L"C:\\Game\\rubiconvr.10.log", "the oldest log kept");

    Check(FileVersion(0x00010002ul, 0x00030004ul) == "1.2.3.4", "a file version's four parts");
    Check(FileVersion(0xFFFF0000ul, 0x0000FFFFul) == "65535.0.0.65535", "each part 16 bits");

    std::printf("log_format_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
