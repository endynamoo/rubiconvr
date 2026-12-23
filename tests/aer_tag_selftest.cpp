// M2 P3: alternate-eye rendering's tagging (src/xr/AerTag.h): the write log, the eye per frame, the tag
// of each Present through the lag, carried frames, mismatches, the newest pair of the two eyes and the
// pacing numbers. Run: build\bin\aer_tag_selftest.exe
#include <cstdio>
#include <string_view>

#include "xr/AerTag.h"

using namespace rv::stereo;
using namespace rv::stereo::aer;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
// A view that says which frame and eye made it (x = frame, y = eye).
EyeView View(uint64_t frame, int eye) {
    EyeView v;
    v.pose.p = {static_cast<float>(frame), static_cast<float>(eye), 0};
    return v;
}
bool From(const Tag& t, uint64_t frame, int eye) {
    return t.eye == eye && t.view.pose.p.x == static_cast<float>(frame) && t.view.pose.p.y == static_cast<float>(eye);
}
}  // namespace

int main() {
    {
        WriteLog<16> log;
        Check(log.EyeFor(1) == kLeft, "the first frame is the left eye");
        log.Note(1, kLeft, View(1, kLeft), 10);
        Check(log.EyeFor(1) == kLeft, "within a frame the eye stays (a second game write)");
        Check(log.EyeFor(2) == kRight, "the next frame is the other eye");
        log.Note(2, kRight, View(2, kRight), 11);
        Check(log.EyeFor(3) == kLeft, "and back");
        // Frame 3 has no game write: frame 4's eye is still the other of the newest record (frame 2).
        Check(log.EyeFor(4) == kLeft, "a frame without writes does not flip the eye");
        log.Note(4, kLeft, View(4, kLeft), 13);

        // lag 2: Present #3 shows frame 1, #4 frame 2, #5 frame 3 (carried from 2), #6 frame 4.
        Tag t = TagPresent(log, 2, 2);
        Check(t.status == TagStatus::TooEarly && !t.Usable(), "Presents before the lag: too early");
        t = TagPresent(log, 3, 2);
        Check(t.status == TagStatus::Ok && t.frame == 1 && From(t, 1, kLeft) && t.headFrame == 10,
              "Present 3 with lag 2: frame 1's left eye, its own view");
        t = TagPresent(log, 4, 2);
        Check(t.status == TagStatus::Ok && From(t, 2, kRight), "Present 4: frame 2's right eye");
        t = TagPresent(log, 5, 2);
        Check(t.status == TagStatus::Carried && t.frame == 3 && t.recordOf == 2 && From(t, 2, kRight) && t.Usable(),
              "Present 5: frame 3 had no write: frame 2's camera carried (right)");
        t = TagPresent(log, 6, 2);
        Check(t.status == TagStatus::Ok && From(t, 4, kLeft), "Present 6: frame 4's left eye");
        t = TagPresent(log, 5, 1);
        Check(t.status == TagStatus::Ok && From(t, 4, kLeft), "lag 1: Present 5 shows frame 4");
        t = TagPresent(log, 4, 0);
        Check(t.status == TagStatus::Ok && From(t, 4, kLeft), "lag 0: the frame's own Present");
    }
    {
        WriteLog<16> log;
        log.Note(5, kLeft, View(5, kLeft), 1);
        Tag t = TagPresent(log, 5 + 2 + kCarryFrames + 1, 2);
        Check(t.status == TagStatus::NoWrite && !t.Usable(), "beyond the carry: no write (the game's camera)");
        t = TagPresent(log, 4, 0);
        Check(t.status == TagStatus::NoWrite, "before any write: no write");

        log.Note(6, kRight, View(6, kRight), 2);
        log.Note(6, kLeft, View(6, kLeft), 3);
        t = TagPresent(log, 8, 2);
        Check(t.status == TagStatus::Mixed && !t.Usable(), "two eyes written in one frame: a mismatch, no eye");
        log.Note(7, kRight, View(7, kRight), 4);
        log.NoteGameKept(7);
        t = TagPresent(log, 9, 2);
        Check(t.status == TagStatus::GameKept && !t.Usable(), "a failed write: the game's camera, a mismatch");
        log.NoteGameKept(8);
        t = TagPresent(log, 10, 2);
        Check(t.status == TagStatus::GameKept, "a frame with only a failure: the game's camera");
    }
    {
        // The ring forgets frames N or more back; a reused slot never answers for another frame.
        WriteLog<4> log;
        log.Note(1, kLeft, View(1, kLeft), 0);
        log.Note(5, kRight, View(5, kRight), 0);
        WriteRecord r;
        Check(!log.Find(1, &r) && log.Find(5, &r) && r.eye == kRight, "a slot reused by frame 5 does not answer for 1");
        Check(!log.Find(0, &r), "frame 0 never exists");
        log.Clear();
        Check(!log.Find(5, &r) && log.EyeFor(6) == kLeft, "cleared: nothing, the left eye first again");
    }
    {
        // A long steady run: every Present after the lag gets the eye written lag frames earlier,
        // alternating; never the same eye twice in a row.
        WriteLog<32> log;
        int last = kNoEye;
        bool alternates = true, allOk = true;
        for (uint64_t frame = 1; frame <= 500; ++frame) {
            const int eye = log.EyeFor(frame);
            log.Note(frame, eye, View(frame, eye), frame);
            const Tag t = TagPresent(log, frame + 1, 1);  // lag 1: shown at the next Present
            if (t.status != TagStatus::Ok || !From(t, frame, eye)) allOk = false;
            if (eye == last) alternates = false;
            last = eye;
        }
        Check(alternates && allOk, "500 frames: the eyes alternate, each Present tagged with its own frame");
    }
    {
        // Native stereo: the left eye's record carries the right eye's view, the camera and the shift.
        WriteLog<16> log;
        log.Note(3, kLeft, View(3, kLeft), 7);
        float world[16] = {};
        world[12] = 4.5f;
        log.NoteNative(3, View(3, kRight), world, 0.06f);
        const Tag t = TagPresent(log, 5, 2);
        Check(t.status == TagStatus::Ok && t.native && t.eye == kLeft && t.other.pose.p.y == kRight &&
                  t.world[12] == 4.5f && t.shift == 0.06f,
              "native: the tag carries the right eye's view, the camera written and the shift");
        Check(!t.haveGame && t.gameFovY == 0.0f, "native without the game's own camera: the tag says so");
        float gameWorld[16] = {};
        gameWorld[13] = 15.42f;
        log.NoteNative(3, View(3, kRight), world, 0.06f, gameWorld, 0.7854f);
        const Tag g = TagPresent(log, 5, 2);
        Check(g.haveGame && g.gameWorld[13] == 15.42f && g.gameFovY == 0.7854f && g.world[12] == 4.5f,
              "native: the tag carries the game's own camera and FOV of that frame (the camera guard's)");
        log.Note(4, kLeft, View(4, kLeft), 8);
        Check(!TagPresent(log, 6, 2).native, "a frame without the native part says so");
    }
    {
        PairPick p = NewestPair(0, 5, 0);
        Check(!p.show, "one eye alone: no pair");
        p = NewestPair(4, 5, 0);
        Check(p.show && p.id == 5 && p.skew == 1, "left 4, right 5: pair 5, one apart");
        Check(!NewestPair(4, 5, 5).show, "nothing newer than the shown pair");
        p = NewestPair(6, 5, 5);
        Check(p.show && p.id == 6, "a new left image makes a new pair with the same right one");
        p = NewestPair(9, 5, 6);
        Check(p.show && p.skew == 4, "the skew shows an eye falling behind");
    }
    {
        PaceStats s;
        s.AddAge(10);
        s.AddAge(20);
        s.dropped[static_cast<int>(TagStatus::Mixed)] = 2;
        s.dropped[static_cast<int>(TagStatus::GameKept)] = 1;
        s.dropped[static_cast<int>(TagStatus::NoWrite)] = 7;
        Check(s.AgeAvgMs() == 15 && s.ageMaxMs == 20, "image age: average and maximum");
        Check(s.Mismatches() == 3, "mismatches: two eyes in a frame plus the game's camera, not 'no write'");
        Check(PaceStats{}.AgeAvgMs() == 0, "no images: age 0");
        Check(std::string_view(TagStatusName(TagStatus::Carried)) == "carried", "status names");
    }
    {
        // Another camera of ours than counted: both eyes get that record's poses, and keep their frame, eye and lens.
        Tag left, right, drawn;
        left.eye = kLeft, right.eye = kRight, left.frame = right.frame = 100, left.recordOf = 100;
        left.view.fov.angleUp = right.view.fov.angleUp = 0.73f;
        left.view.pose.p.x = 1, left.other.pose.p.x = 2, right.view.pose.p.x = 2, right.other.pose.p.x = 1;
        drawn.eye = kLeft, drawn.frame = drawn.recordOf = 99, drawn.headFrame = 7, drawn.shift = 0.06f, drawn.world[12] = 5;
        drawn.view.pose.p.x = 11, drawn.other.pose.p.x = 12, drawn.view.fov.angleUp = 0.4f;
        Labels labels;
        labels.Add(100, drawn);
        Check(labels.Find(100) && !labels.Find(99) && !labels.Find(0), "labels: found by the pair's frame");
        for (int k = 0; k < 2; ++k) {  // twice: the same
            Relabel(&left, *labels.Find(100));
            Relabel(&right, *labels.Find(100));
        }
        Check(left.view.pose.p.x == 11 && left.other.pose.p.x == 12 && right.view.pose.p.x == 12 && right.other.pose.p.x == 11, "relabel: each eye its own pose");
        Check(left.frame == 100 && right.frame == 100 && left.eye == kLeft && right.eye == kRight && left.view.fov.angleUp == 0.73f &&
                  left.recordOf == 99 && left.headFrame == 7 && right.world[12] == 5 && right.shift == 0.06f,
              "relabel: frame, eye and lens stay, the camera is the other record's");
        for (uint64_t f = 101; f < 109; ++f) labels.Add(f, drawn);
        Check(!labels.Find(100) && labels.Find(108), "labels: the last eight");
    }
    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "all passed", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
