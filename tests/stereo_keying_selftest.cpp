// Native stereo's keying (src/xr/StereoKeying.h): pairs by frame id, the newest complete pair, the
// view submitted. Run: build\bin\stereo_keying_selftest.exe
#include <cstdio>

#include "xr/StereoKeying.h"

using namespace rv::stereo;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
// A record whose view says which frame and eye made it (x = frame, y = eye).
EyeRecord Rec(uint64_t id, int eye, int slot = 0) {
    EyeRecord r;
    r.frameId = id;
    r.view.pose.p = {static_cast<float>(id), static_cast<float>(eye), 0};
    r.slot = slot;
    return r;
}
bool Made(const EyeRecord& r, uint64_t id, int eye) {
    return r.frameId == id && r.view.pose.p.x == static_cast<float>(id) && r.view.pose.p.y == static_cast<float>(eye);
}
}  // namespace

int main() {
    {
        PairBook<4> book;
        EyePair p;
        Check(!book.Newest(0, &p), "empty: no pair");
        book.Add(0, Rec(1, 0));
        Check(!book.Newest(0, &p), "the left eye alone is never shown");
        book.Add(1, Rec(1, 1));
        Check(book.Newest(0, &p) && p.frameId == 1 && Made(p.eye[0], 1, 0) && Made(p.eye[1], 1, 1), "frame 1 paired, each eye its own");
        Check(!book.Newest(1, &p), "nothing newer than the shown frame");
        book.Add(0, Rec(2, 0));
        Check(book.Newest(0, &p) && p.frameId == 1, "frame 2 half there: frame 1 stays the newest pair");
        book.Add(1, Rec(2, 1));
        Check(book.Newest(1, &p) && p.frameId == 2 && Made(p.eye[1], 2, 1), "frame 2 complete");
    }
    {
        PairBook<4> book;
        EyePair p;
        book.Add(1, Rec(4, 1));  // out of order, the right eye first
        book.Add(0, Rec(3, 0));
        book.Add(1, Rec(3, 1));
        book.Add(0, Rec(4, 0));
        Check(book.Newest(0, &p) && p.frameId == 4, "any arrival order: the newest complete pair (4)");
        book.Add(0, Rec(6, 0));  // frame 5 lost its left eye; 6 complete
        book.Add(1, Rec(5, 1));
        book.Add(1, Rec(6, 1));
        Check(book.Newest(4, &p) && p.frameId == 6 && Made(p.eye[0], 6, 0), "a frame missing an eye is skipped, never shown half");
    }
    {
        PairBook<2> book;
        book.Add(0, Rec(1, 0, 1));
        book.Add(0, Rec(2, 0, 2));
        const EyeRecord out = book.Add(0, Rec(3, 0, 3));
        Check(out.frameId == 1 && out.slot == 1, "full: the oldest of that eye is pushed out (its slot returned)");
        const EyeRecord same = book.Add(0, Rec(3, 0, 4));
        Check(same.frameId == 0, "the same frame again replaces it, nothing pushed out");
        book.Add(1, Rec(3, 1));
        EyePair p;
        Check(book.Newest(0, &p) && p.eye[0].slot == 4, "the replacement is the one paired");
        int dropped = 0;
        book.DropUpTo(3, [&](const EyeRecord&) { ++dropped; });
        Check(dropped == 3 && !book.Newest(0, &p), "DropUpTo forgets every record up to the shown frame");
    }
    {
        EyePair shown;
        shown.frameId = 7;
        shown.eye[0] = Rec(7, 0);
        shown.eye[1] = Rec(7, 1);
        EyeView latest;
        latest.pose.p = {99, 99, 99};
        latest.fov.angleLeft = -1;
        const EyeView l = ViewToSubmit(shown, 0, latest), r = ViewToSubmit(shown, 1, latest);
        Check(l.pose.p.x == 7 && l.pose.p.y == 0 && r.pose.p.y == 1, "each eye submits the view its image was rendered with");
        Check(l.pose.p.x != latest.pose.p.x && l.fov.angleLeft != latest.fov.angleLeft, "not the newest located view");
        Check(PairAge(10, 7) == 3 && PairAge(7, 7) == 0 && PairAge(5, 7) == 0, "the pair's age in headset frames");
    }
    std::printf("stereo_keying_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
