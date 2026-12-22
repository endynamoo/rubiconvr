// The camera trace's thread (render/CamTraceLive.h; the pure parts: camtrace/CamTrace.h).
//
// Threads: this file's one thread (priority lowest) does every allocation, every file read and write
// and every log line. The camera write's passes only call g_ring.Begin / End (lock-free, no I/O).
#include "render/CamTraceLive.h"

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

#include "common/Exiting.h"
#include "common/Log.h"

namespace rv::camtrace {

Ring g_ring;

namespace {

constexpr size_t kCapacity = 1u << 16;  // records: 16 MB, committed only while a window is open

std::wstring g_dir;
std::atomic<bool> g_started{false};

int64_t Qpc() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

bool ReadText(const std::wstring& path, std::string* out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char buf[2048];
    DWORD got = 0;
    const BOOL ok = ReadFile(f, buf, sizeof(buf), &got, nullptr);
    CloseHandle(f);
    if (!ok) return false;
    out->assign(buf, got);
    return true;
}

// The window's records to the CSV and the log. `threshold` in metres.
void Dump(double qpcPerSec, double thresholdM) {
    std::vector<Record> records;
    const size_t count = g_ring.Count();
    records.reserve(count);
    for (size_t i = 0; i < count; ++i) records.push_back(g_ring.At(i));
    const uint64_t dropped = g_ring.Dropped();
    const int64_t start = g_ring.start();

    const std::wstring path = g_dir + kCsvFile;
    size_t rows = 0;
    bool wroteFile = false;
    if (FILE* f = _wfopen(path.c_str(), L"wb")) {
        std::setvbuf(f, nullptr, _IOFBF, 1 << 20);
        std::fprintf(f, "%s\n", kCsvHeader);
        char row[2048];
        for (const Record& r : records) {
            const int n = CsvRow(row, sizeof(row), r, start, qpcPerSec);
            if (n <= 0 || n >= static_cast<int>(sizeof(row))) continue;
            std::fwrite(row, 1, static_cast<size_t>(n), f);
            std::fputc('\n', f);
            ++rows;
        }
        wroteFile = std::fclose(f) == 0;
    }
    if (wroteFile) {
        Log("cam trace: %zu records (%llu older ones dropped: the ring holds %zu) written to %ls: python -I "
            "tools/cam_trace_report.py <that file>",
            rows, static_cast<unsigned long long>(dropped), kCapacity, kCsvFile);
    } else {
        Log("cam trace: could NOT write %ls (%zu records): the statistics below are all there is", kCsvFile, count);
    }

    const Summary s = Summarize(records, qpcPerSec, thresholdM);
    if (s.cam < 0 || s.frames < 3) {
        Log("cam trace: %zu records, but no camera with a game write and a write of ours (the head camera not on, or "
            "not in play): nothing to analyse",
            s.records);
        return;
    }
    Log("cam trace: cam%d: %zu game writes in %.2f s (%.1f a second), ours written at %zu%s; %zu in a Present that "
        "already had one; anchor: none at %zu, held at %zu, the frame's read late (KickAndWait timed out) at %zu, the "
        "same read as the frame before at %zu, age min/avg/max %.0f/%.0f/%.0f us; head pose the same as the frame "
        "before at %zu; a reversal is a kink over %.2f mm (0.1 deg per mm for yaws)",
        s.cam, s.frames, s.seconds, s.seconds > 0 ? static_cast<double>(s.frames - 1) / s.seconds : 0.0, s.wrote,
        s.alternateEyes ? " (alternate-eye stereo: the LEFT eye's frames only)" : "", s.samePresent, s.noAnchor, s.held,
        s.kickTimeouts, s.staleAnchor, s.ageMinUs, s.ageAvgUs, s.ageMaxUs, s.staleHead, thresholdM * 1000.0);
    for (const NamedStats& n : s.series) Log("cam trace:   %s", StatsText(n.name, n.stats, n.degrees).c_str());
    const SeriesStats* cam = nullptr;
    const SeriesStats* rel = nullptr;
    for (const NamedStats& n : s.series) {
        if (!std::strcmp(n.name, "camera (ours)")) cam = &n.stats;
        if (!std::strcmp(n.name, "camera - acPos")) rel = &n.stats;
    }
    Log("cam trace: summary: %zu frames; the camera's step min/avg/max %.2f/%.2f/%.2f mm; %zu reversals (%.1f a "
        "second); against the AC (camera - acPos) %zu reversals (%.1f a second), stayed within %.3f m; the input that "
        "reverses most: %s (%zu)",
        s.frames, cam ? cam->stepMin * 1000.0 : 0.0, cam ? cam->stepAvg * 1000.0 : 0.0, cam ? cam->stepMax * 1000.0 : 0.0,
        cam ? cam->reversals : static_cast<size_t>(0), cam ? cam->reversalsPerSecond : 0.0,
        rel ? rel->reversals : static_cast<size_t>(0), rel ? rel->reversalsPerSecond : 0.0, rel ? rel->extent : 0.0,
        s.worstReversals ? s.worstInput : "none", s.worstReversals);
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("camera trace");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    const double qpcPerSec = static_cast<double>(freq.QuadPart);
    const std::wstring path = g_dir + kFile;
    bool first = true, had = false;
    FILETIME lastWrite{};
    Record* buffer = nullptr;
    double thresholdM = 0.001;
    while (!exiting::Leaving()) {
        if (g_ring.state() == Ring::kRecording) {
            if (!g_ring.Expired(Qpc())) {
                Sleep(50);
                continue;
            }
            g_ring.Close();
            Dump(qpcPerSec, thresholdM);
            g_ring.Release();
            if (buffer) VirtualFree(buffer, 0, MEM_RELEASE);
            buffer = nullptr;
            // The file as it is now is the one that was recorded: only a later save arms again.
            WIN32_FILE_ATTRIBUTE_DATA now{};
            had = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &now) != 0;
            if (had) lastWrite = now.ftLastWriteTime;
            continue;
        }
        Sleep(250);
        WIN32_FILE_ATTRIBUTE_DATA info{};
        const bool has = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) != 0;
        const bool changed = has != had || (has && CompareFileTime(&info.ftLastWriteTime, &lastWrite) != 0);
        if (!changed && !first) continue;
        const bool atStart = first;
        first = false;
        had = has;
        if (has) lastWrite = info.ftLastWriteTime;
        if (!has) continue;
        std::string text;
        if (!ReadText(path, &text)) continue;
        const ConfigParse p = ParseConfig(text);
        if (atStart) {
            Log("cam trace: %ls is there (%s%s%s): save it again to record (nothing is recorded at start-up)", kFile,
                p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str());
            continue;
        }
        if (!p.config.on) {
            Log("cam trace: %ls: %s%s%s: not recording", kFile, p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ",
                p.errors.c_str());
            continue;
        }
        buffer = static_cast<Record*>(VirtualAlloc(nullptr, kCapacity * sizeof(Record), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        if (!buffer) {
            Log("cam trace: no memory for the ring (%zu MB): not recording", kCapacity * sizeof(Record) >> 20);
            continue;
        }
        std::memset(buffer, 0, kCapacity * sizeof(Record));  // every page touched now, not by the camera write
        thresholdM = static_cast<double>(p.config.reversalMm) / 1000.0;
        const int64_t start = Qpc();
        const int64_t end = start + static_cast<int64_t>(static_cast<double>(p.config.seconds) * qpcPerSec);
        if (!g_ring.Arm(buffer, kCapacity, start, end)) {
            if (buffer) VirtualFree(buffer, 0, MEM_RELEASE);
            buffer = nullptr;
            continue;
        }
        Log("cam trace: %ls: RECORDING every camera write for %.0f s (%s%s%s); then %ls and the statistics here", kFile,
            p.config.seconds, p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str(), kCsvFile);
    }
    return 0;
}

}  // namespace

void Start(const std::wstring& dir) {
    if (g_started.exchange(true)) return;
    g_dir = dir;
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
}

}  // namespace rv::camtrace
