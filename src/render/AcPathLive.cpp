// The camera's path meter, the running part (render/AcPathLive.h; the maths: camwrite/AcPath.h).
//
// Threads: Push is the camera watcher's, PushDrawn whoever holds the palettes' write lock; each has a ring of its own. Everything else
// is the keeper's thread's: no locks.
#include "render/AcPathLive.h"

#include <windows.h>

#include <cstdio>

#include "body/LivePlace.h"
#include "common/Log.h"

namespace rv::acpath {
namespace {

struct Root {
    uint64_t present = 0;
    V3 at, place;
};
Ring<Note, 512> g_notes;
Ring<Root, 1024> g_roots;

// The keeper's thread from here on.
constexpr uint32_t kMostRows = 120u * 600u;  // ten minutes at 120 frames a second: about 20 MB
std::wstring g_dir;
bool g_csv = false;
int g_step = 0;
FILE* g_file = nullptr;
uint32_t g_rows = 0;
int64_t g_start = 0, g_startDisplay = 0;

double PerSecond() {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return static_cast<double>(f.QuadPart);
}

Book& TheBook() {
    static Book book(PerSecond());
    return book;
}

void Close() {
    if (!g_file) return;
    std::fclose(g_file);
    g_file = nullptr;
    Log("path: %ls: %u frames written", kCsvFile, g_rows);
}

void WriteRow(const Row& r) {
    if (!g_csv || g_rows >= kMostRows) return;
    if (!g_file) {
        g_file = _wfsopen((g_dir + kCsvFile).c_str(), L"wb", _SH_DENYNO);
        if (!g_file) {
            Log("path: could NOT write %ls: no rows (the `path:` line goes on)", kCsvFile);
            g_csv = false;
            return;
        }
        std::setvbuf(g_file, nullptr, _IOFBF, 1 << 16);
        std::fprintf(g_file, "%s\n", kCsvHeader);
        g_rows = 0;
        g_start = r.n.qpc;
        g_startDisplay = r.n.displayTime;
    }
    static const double perSec = PerSecond();
    char row[640];
    const int n = CsvRow(row, sizeof(row), r, g_start, g_startDisplay, perSec);
    if (n <= 0 || n >= static_cast<int>(sizeof(row))) return;
    std::fwrite(row, 1, static_cast<size_t>(n), g_file);
    std::fputc('\n', g_file);
    if (++g_rows >= kMostRows) Close();
}

}  // namespace

void Push(const Note& n) { g_notes.Push(n); }
void PushDrawn(uint64_t present, V3 root, V3 place) { g_roots.Push({present, root, place}); }

void Configure(const std::wstring& dir, bool csv, int step) {
    g_dir = dir;
    if (g_csv && !csv) Close();
    if (csv && !g_csv) {
        g_rows = 0;
        Log("path: `path csv`: every frame's path of the camera and of the AC goes into %ls until the word is gone", kCsvFile);
    }
    g_csv = csv;
    g_step = step;
}

void Tick() {
    Book& book = TheBook();
    Note n;
    while (g_notes.Pop(&n)) book.Add(n, [](const Row& r) { WriteRow(r); });
    Root root;
    while (g_roots.Pop(&root)) book.Drawn(root.present, root.at, root.place);
}

void LogSecond() {
    const Second s = TheBook().Take();
    if (!s.frames) return;
    Log("path: %s", SecondText(s, liveplace::StepText(static_cast<liveplace::Step>(g_step))).c_str());
    if (const uint32_t lost = g_notes.TakeDropped() + g_roots.TakeDropped()) Log("path: %u notes lost (a full ring)", lost);
    if (g_file) std::fflush(g_file);
}

}  // namespace rv::acpath
