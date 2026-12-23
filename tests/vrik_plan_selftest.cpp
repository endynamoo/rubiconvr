// M3, the VRIK body: the switch file, the bone writes a new pose makes, and the book-keeping of what
// held (src/body/VrikPlan.h). Run:
//   build\bin\vrik_plan_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "body/VrikPlan.h"

using namespace rv::vrik;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

// A chain of five bones, each 1 m below its parent, with a side bone on the third.
struct Chain {
    std::vector<int16_t> parents{-1, 0, 1, 2, 3, 2};
    std::vector<Qs> local, model;
    Chain() {
        local.resize(parents.size());
        for (size_t i = 1; i < local.size(); ++i) local[i].t = {0, -1, 0};
        local[5].t = {0.3f, 0, 0};
        local[1].q = AxisAngle({0, 0, 1}, 0.3f);
        Compose();
    }
    void Compose() {
        model.resize(local.size());
        for (int i = 0; i < static_cast<int>(local.size()); ++i) ModelFromLocal(local, parents, i, &model[i]);
    }
};

void Bytes(const Qs& x, uint8_t* out) {
    std::memset(out, 0, kQs);
    StoreQs(out, x);
}
std::vector<uint8_t> ArrayBytes(const std::vector<Qs>& pose) {
    std::vector<uint8_t> b(pose.size() * kQs);
    for (size_t i = 0; i < pose.size(); ++i) Bytes(pose[i], b.data() + i * kQs);
    return b;
}
}  // namespace

int main() {
    // ---- The switch file ----
    {
        ConfigParse p = ParseConfig("");
        Check(!p.config.Any() && !p.config.Writes() && p.errors.empty() && Has(p.notes, "off"), "an empty file: off");
        p = ParseConfig("# just a note\n\n");
        Check(!p.config.Any(), "only a comment: off");
        p = ParseConfig("probe\n");
        Check(p.config.probe && p.config.Any() && !p.config.Writes() && Has(p.notes, "probe only"), "probe: read-only");
        p = ParseConfig("probe\r\ntest raise\r\nat render\r\nspace model\r\nbone L_ForeArm\r\naxis x\r\ndeg -45\r\nsubtree off\r\n");
        const Config& c = p.config;
        Check(c.probe && c.test && !c.arms && c.at == Hook::Render && c.space == Space::Model && c.bone == "L_ForeArm" && c.axis == 0 &&
                  c.deg == -45 && !c.subtree && p.errors.empty(),
              "test raise with every one of its words (CRLF lines)");
        Check(Has(p.notes, "L_ForeArm") && Has(p.notes, "render") && Has(p.notes, "alone"), "... and the note says them");
        p = ParseConfig("test raise");
        Check(p.config.test && p.config.at == Hook::Pose && p.config.space == Space::Both && p.config.bone == "R_UpperArm" &&
                  p.config.axis == 2 && p.config.deg == 60 && p.config.subtree,
              "test raise alone: the right upper arm, 60 deg about z, at pose, both arrays");
        for (const char* at : {"camera", "present", "render", "pose"}) {
            p = ParseConfig(std::string("test raise\nat ") + at);
            Check(std::string(HookText(p.config.at)) == at && p.errors.empty(), at);
        }
        p = ParseConfig("arms on\nat present\nscale 5.5\nhuman_arm 0.7\norigin shoulder\nyaw mech\nyaw_offset 180\nflip_x\nwrist off\n"
                        "elbow 1 0.5 0.25\nhinge -y\nlimit 30 170 120\nsmooth 0.05\nweight 0.8\nleft off\nfingers on\nfinger_deg 45\n"
                        "finger_flip on\n");
        const Config& a = p.config;
        Check(a.arms && !a.test && a.at == Hook::Present && !a.autoScale && a.scale == 5.5f && a.humanArm == 0.7f && a.fromShoulder &&
                  !a.yawFromView && a.yawOffsetDeg == 180 && a.flipX && !a.wrist && a.elbowOut == 1 && a.elbowDown == 0.5f &&
                  a.elbowBack == 0.25f && a.hinge == -2 && a.limits.elbowMinDeg == 30 && a.limits.elbowMaxDeg == 170 &&
                  a.limits.shoulderDeg == 120 && a.smooth == 0.05f && a.weight == 0.8f && !a.left && a.right && a.fingers &&
                  a.fingerDeg == 45 && a.fingerFlip && p.errors.empty(),
              "arms on with every one of its words");
        // A file with nothing but `arms on` is what a new player has: the values the owner plays with.
        p = ParseConfig("arms on\n");
        Check(p.config.at == Hook::Pose && p.config.armLength == 1.1f && p.config.aimOffset[0][0] == -22 && p.config.aimOffset[1][0] == -22 &&
                  p.config.torsoLimitDeg == 180 && p.config.muzzle[0] == 3.6f && p.config.muzzle[1] == 0.37f && p.config.bareHands && p.config.anyParts,
              "`arms on` alone: the tested values");
        p = ParseConfig("arms on\nbare_hands off\nany_parts off\n");
        Check(!p.config.bareHands && !p.config.anyParts && p.errors.empty() && Has(p.notes, "bare_hands off") && Has(p.notes, "any_parts off"),
              "bare_hands off, any_parts off: as it was before them");
        p = ParseConfig("arms on\nscale 5\nscale auto\n");
        Check(p.config.autoScale, "scale auto after a number: auto again");
        p = ParseConfig("arms off\nprobe off\n");
        Check(!p.config.Any(), "arms off, probe off: off");
        p = ParseConfig("arms on\ntest raise\n");
        Check(p.config.arms && !p.config.test && Has(p.errors, "arms on is used"), "both writers asked for: arms, and it says so");
        p = ParseConfig("arms on\nat nowhere\nspace sideways\nscale 1000\ndeg 999\nwobble 3\nhinge w\nlimit 170 30 120\nelbow 0 0 0\n");
        Check(p.config.arms && p.config.at == Hook::Pose && p.config.space == Space::Both && p.config.autoScale && p.config.deg == 60 &&
                  p.config.hinge == 0 && p.config.limits.elbowMinDeg == 20 && p.config.elbowDown == 0.8f,
              "words that make no sense change nothing");
        Check(Has(p.errors, "line 2") && Has(p.errors, "line 3") && Has(p.errors, "line 4") && Has(p.errors, "line 5") &&
                  Has(p.errors, "wobble") && Has(p.errors, "line 7") && Has(p.errors, "line 8") && Has(p.errors, "line 9"),
              "... and each is named with its line");
        V3 h;
        Check(!HingeAxis(0, &h) && HingeAxis(-2, &h) && h.y == -1 && h.x == 0 && HingeAxis(3, &h) && h.z == 1, "the hinge word as an axis");
    }

    // ---- The writes a new pose makes ----
    {
        Chain c;
        std::vector<Qs> next = c.model;
        const int moved = TurnSubtree(&next, c.parents, 2, AxisAngle({1, 0, 0}, 0.5f));
        Check(moved == 4, "turning bone 2 moves it, its two below and its side bone");
        Plan p = PlanWrites(c.model, &c.local, next, c.parents, Space::Both);
        Check(p.ok && p.modelBones == 4 && p.localBones == 1, "both arrays: four model bones, ONE local bone (the others ride it)");
        bool localIsBone2 = false;
        for (const BoneWrite& w : p.writes)
            if (w.array == Array::Local) localIsBone2 = w.bone == 2 && Len(w.value.t - c.local[2].t) == 0;
        Check(localIsBone2, "the local write is bone 2's turn, its offset untouched");
        // A bone moved in its parent on purpose (arm_length): its local offset is written too, and only its own.
        {
            std::vector<Qs> further = c.model;
            const V3 out = (c.model[2].t - c.model[1].t) * 0.2f;
            for (size_t i = 0; i < further.size(); ++i)
                if (IsUnder(c.parents, static_cast<int>(i), 2)) further[i].t = further[i].t + out;
            const Plan q = PlanWrites(c.model, &c.local, further, c.parents, Space::Both);
            Check(q.ok && q.localBones == 1, "a bone pushed out along its parent: one local bone");
            for (const BoneWrite& w : q.writes)
                if (w.array == Array::Local)
                    Check(w.bone == 2 && std::fabs(Len(w.value.t) - 1.2f * Len(c.local[2].t)) < 1e-3f, "... at 1.2 times its offset");
        }
        // Applying the local write and composing gives the new model pose.
        Chain applied = c;
        for (const BoneWrite& w : p.writes)
            if (w.array == Array::Local) applied.local[w.bone] = w.value;
        applied.Compose();
        bool same = true;
        for (size_t i = 0; i < next.size(); ++i) same = same && Diff(applied.model[i], next[i]).metres < 1e-4f && Diff(applied.model[i], next[i]).radians < 1e-3f;
        Check(same, "the local write, composed up the parents, is the model pose that was written");
        p = PlanWrites(c.model, &c.local, next, c.parents, Space::Model);
        Check(p.ok && p.modelBones == 4 && p.localBones == 0, "space model: only the model array");
        p = PlanWrites(c.model, &c.local, next, c.parents, Space::Local);
        Check(p.ok && p.modelBones == 0 && p.localBones == 1, "space local: only the one local bone");
        p = PlanWrites(c.model, nullptr, next, c.parents, Space::Both);
        Check(!p.ok && p.writes.empty(), "both asked for without a local array: refused (the caller asks for model alone)");
        p = PlanWrites(c.model, nullptr, next, c.parents, Space::Model);
        Check(p.ok && p.modelBones == 4, "model alone needs no local array");
        p = PlanWrites(c.model, &c.local, c.model, c.parents, Space::Both);
        Check(!p.ok && Has(p.why, "the game's"), "a new pose equal to the game's: nothing to write");
        std::vector<Qs> nan = next;
        nan[3].t.y = NAN;
        p = PlanWrites(c.model, &c.local, nan, c.parents, Space::Both);
        Check(!p.ok && p.writes.empty(), "a NaN in the new pose: nothing is written at all");
        Chain scaled;
        scaled.local[2].s = {2, 2, 2};
        scaled.Compose();
        std::vector<Qs> sNext = scaled.model;
        TurnSubtree(&sNext, scaled.parents, 3, AxisAngle({1, 0, 0}, 0.5f));
        p = PlanWrites(scaled.model, &scaled.local, sNext, scaled.parents, Space::Both);
        Check(!p.ok && Has(p.why, "scale") && p.bone >= 0, "a moved bone under a scaled parent: refused, and it says which");
        for (const float size : {1.03f, 1.111f}) {
            Chain little;
            little.local[2].s = {size, size, size};
            little.Compose();
            std::vector<Qs> lNext = little.model;
            TurnSubtree(&lNext, little.parents, 3, AxisAngle({1, 0, 0}, 0.5f));
            p = PlanWrites(little.model, &little.local, lNext, little.parents, Space::Both);
            std::vector<Qs> lLocal = little.local;
            for (const BoneWrite& w : p.writes)
                if (w.array == Array::Local) lLocal[w.bone] = w.value;
            bool one = p.ok && p.localBones == 1;
            for (int i = 0; i < static_cast<int>(lNext.size()); ++i) {
                Qs m;
                one = one && ModelFromLocal(lLocal, little.parents, i, &m) && Diff(m, lNext[i]).metres < 1e-3f && Diff(m, lNext[i]).radians < 1e-3f;
            }
            Check(one, size > 1.1f ? "a parent at 1.11, the most the game goes to: written too" : "a parent 3 % off scale 1: written, and the local array composes into the new pose");
        }

        PoseSync s = CheckSync(c.local, c.model, c.parents);
        Check(s.checked == 6 && s.agree == 6 && s.worstM < 1e-5f, "a local array and its model array: one pose");
        s = CheckSync(c.local, next, c.parents);
        Check(s.agree < 6 && s.worstDeg > 20, "after the model array alone was turned: not one pose");
        s = CheckSync(c.model, c.model, c.parents);
        Check(s.agree <= 2, "two model arrays are not a local and a model one");
    }

    // ---- Did it hold? ----
    {
        Chain c;
        std::vector<uint8_t> game = ArrayBytes(c.model);
        std::vector<Qs> next = c.model;
        TurnSubtree(&next, c.parents, 3, AxisAngle({1, 0, 0}, 0.5f));
        std::vector<uint8_t> mem = game;  // the game's memory
        Ledger l;
        auto write = [&](int bone) {
            uint8_t ours[kQs];
            std::memcpy(ours, mem.data() + bone * kQs, kQs);
            StoreQs(ours, next[bone]);
            l.Wrote(Array::Model, bone, ours, mem.data() + bone * kQs);
            std::memcpy(mem.data() + bone * kQs, ours, kQs);
        };
        write(3);
        write(4);
        l.Batch(Array::Model);
        Check(l.Writes(Array::Model) == 1 && l.AnyLive(Array::Model) && !l.AnyLive(Array::Local), "one write of two bones is one write");
        Check(l.Look(Array::Model, Hook::Render, mem.data(), 6) == 2 && l.Count(Array::Model, Hook::Render).held == 1, "at render: still ours");
        l.Look(Array::Model, Hook::Render, mem.data(), 6);
        Check(l.Count(Array::Model, Hook::Render).held == 1, "a second look from the same hook point is not counted again");
        Check(std::memcmp(l.GameBytes(Array::Model, 3), game.data() + 3 * kQs, kQs) == 0 && !l.GameBytes(Array::Model, 2) &&
                  !l.GameBytes(Array::Local, 3),
              "the game's own bytes of a bone that holds ours are kept (the next pose starts from them)");
        Check(l.Look(Array::Model, Hook::Present, mem.data(), 6) == 2 && l.Count(Array::Model, Hook::Present).held == 1, "at present: still ours");
        // A held write written again: the game's bytes stay the game's, not our own last value.
        write(3);
        write(4);
        l.Batch(Array::Model);
        Check(std::memcmp(l.GameBytes(Array::Model, 3), game.data() + 3 * kQs, kQs) == 0, "writing over our own held value keeps the game's bytes");
        // The game's animation writes bone 3 again.
        Qs anim = c.model[3];
        anim.t.x += 0.01f;
        Bytes(anim, mem.data() + 3 * kQs);
        Check(l.Look(Array::Model, Hook::Camera, mem.data(), 6) == 1 && l.Count(Array::Model, Hook::Camera).partly == 1,
              "the game rewrote one of the two bones: partly");
        Check(!l.GameBytes(Array::Model, 3) && l.GameBytes(Array::Model, 4), "the rewritten bone's base is the array again");
        Bytes(c.model[4], mem.data() + 4 * kQs);
        l.Look(Array::Model, Hook::Present, mem.data(), 6);
        Check(!l.AnyLive(), "both rewritten: nothing of ours is left");
        write(3);
        write(4);
        l.Batch(Array::Model);
        uint8_t now[kQs];
        Bytes(anim, now);
        Check(std::memcmp(l.GameBytes(Array::Model, 3), now, kQs) == 0, "a write after the game's: its new bytes are the base");
        std::memcpy(mem.data(), game.data(), mem.size());
        Check(l.Look(Array::Model, Hook::Camera, mem.data(), 6) == 0 && l.Count(Array::Model, Hook::Camera).reverted == 1,
              "the game rewrote everything before the next camera: reverted");
        // A bone posed before and not this time is handed back.
        write(3);
        write(4);
        l.Batch(Array::Model);
        write(3);
        std::vector<Kept> stale;
        l.Batch(Array::Model, &stale);
        Check(stale.size() == 1 && stale[0].bone == 4 && !l.GameBytes(Array::Model, 4) && l.GameBytes(Array::Model, 3),
              "a bone written last time and not this time comes back as stale (to be put back)");
        // The two arrays do not disturb each other.
        uint8_t ours[kQs] = {1}, cur[kQs] = {2};
        l.Wrote(Array::Local, 3, ours, cur);
        l.Batch(Array::Local, &stale);
        Check(stale.size() == 1 && l.GameBytes(Array::Model, 3) && l.GameBytes(Array::Local, 3), "a write of the local array leaves the model array's kept bones");
        l.EndSecond();
        Check(l.Count(Array::Model, Hook::Camera).reverted == 0 && l.Writes(Array::Model) == 0 && l.AnyLive(), "a new second: counts at zero, what is kept stays");
        l.Clear();
        Check(!l.AnyLive() && l.All().empty(), "cleared");
    }

    // ---- When the game writes the pose ----
    {
        PoseClock k;
        Check(!k.Visit(Array::Model, Hook::Present, 10), "the first look sees no change");
        Check(k.Visit(Array::Model, Hook::Camera, 11) && k.Changed(Array::Model, Hook::Present, Hook::Camera) == 1,
              "changed between present and camera: the game's animation ran there");
        Check(!k.Visit(Array::Model, Hook::Render, 11) && !k.Visit(Array::Model, Hook::Present, 11) &&
                  k.Changed(Array::Model, Hook::Camera, Hook::Render) == 0,
              "unchanged from camera through render to present");
        k.Visit(Array::Model, Hook::Camera, 12);
        k.Left(Array::Model, 99);  // our own write at camera
        Check(!k.Visit(Array::Model, Hook::Render, 99), "our own write is not the game's change");
        Check(k.Visit(Array::Model, Hook::Present, 12) && k.Changed(Array::Model, Hook::Render, Hook::Present) == 1,
              "our bytes gone between render and present: counted there");
        Check(k.Changed(Array::Local, Hook::Present, Hook::Camera) == 0, "the local array has its own clock");
        k.EndSecond();
        Check(k.Changed(Array::Model, Hook::Present, Hook::Camera) == 0 && !k.Visit(Array::Model, Hook::Camera, 12), "a new second keeps the last look");
        const uint8_t a[4] = {1, 2, 3, 4}, b[4] = {1, 2, 3, 5};
        Check(HashBytes(a, 4) != HashBytes(b, 4) && HashBytes(a, 4) == HashBytes(a, 4), "the hash tells one byte's change");
    }

    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
