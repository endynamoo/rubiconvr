// The report's zip (src/launcher/ZipWrite.h), unpacked by a small reader of the test's own. With two arguments it packs a file into
// a zip, for a look with other programs. Run:
//   build\bin\zip_write_selftest.exe [in out.zip]
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

#include "launcher/ZipWrite.h"
#include "zip_read.h"

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

bool Round(const std::string& text) {
    std::string back;
    return ziptest::Inflate(rv::zipwrite::Deflate(text), &back) && back == text;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc == 3) {
        std::ifstream in(argv[1], std::ios::binary);
        const std::string data((std::istreambuf_iterator<char>(in)), {});
        const auto t = std::chrono::steady_clock::now();
        rv::zipwrite::Zip zip({2026, 12, 22, 19, 0, 31});
        zip.Add("log.txt", data);
        zip.Add("notes/empty.txt", "");
        const std::string out = zip.Finish();
        std::printf("%zu -> %zu bytes, %.0f ms\n", data.size(), out.size(), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count());
        std::ofstream(argv[2], std::ios::binary).write(out.data(), static_cast<std::streamsize>(out.size()));
        return 0;
    }
    Check(rv::zipwrite::Crc32("123456789") == 0xCBF43926u, "the CRC's known value");
    Check(Round(""), "nothing");
    Check(Round("a") && Round("abc") && Round("abcd"), "shorter than a match");
    Check(Round(std::string(100000, 'z')), "one letter, 100,000 times");
    std::string all;
    for (int i = 0; i < 70000; ++i) all += static_cast<char>((i * 7919) >> 3);
    Check(Round(all), "every byte value");
    std::string log;
    for (int i = 0; i < 9000; ++i) log += "[18:58:" + std::to_string(i % 60) + "." + std::to_string(i * 37 % 1000) + "] xr: per second: " + std::to_string(i * i % 997) + " headset frames\n";
    Check(Round(log), "a log longer than the window");
    Check(rv::zipwrite::Deflate(log).size() * 4 < log.size(), "and much smaller");
    uint32_t seed = 1;
    std::string noise;
    for (int i = 0; i < 200000; ++i) seed = seed * 1664525u + 1013904223u, noise += static_cast<char>(seed >> 24);
    Check(Round(noise + noise.substr(0, 40000)), "noise, and a match far back");
    rv::zipwrite::Zip zip({2026, 12, 22, 19, 0, 31});
    zip.Add("a.txt", "hello");
    const std::string out = zip.Finish();
    Check(out.substr(0, 4) == "PK\3\4" && out.substr(out.size() - 22, 4) == "PK\5\6", "the zip's first and last marks");
    std::printf("zip_write_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
