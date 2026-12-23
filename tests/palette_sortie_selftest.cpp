// The AC's bones as drawn, the running module (src/render/Palette.cpp) through a sortie as run62's log shows the real
// game: 133 bones, helpers that move with their neighbours for as long as one looks (HandTwist with the Wrist, the left
// fingers with the hand), an AC at 0 to 229 m/s turning at up to 250 deg/s, the VRIK body's chest, arms and wrists on it.
// - Every draw has ONE descriptor table, right behind the last draw's in the visible heap: read past its end, it shows
//   the next draws' buffers. The base pass, the gun's shader and the shadow passes have root signatures of their own.
// - Every draw of a part has a copy of its palette of its own, in a buffer of a fixed size class; what is behind the
//   part's own bones there is the AC's root matrix or whatever the ring held before.
// - Another mech with the same arms (the same mesh, so the same draw) comes close.
// The question at every frame: are the arms, the chest and what the hands hold ALL the player's, or ALL the game's?
// The hooks, the bridge, the camera and the log are stand-ins (palette_world.h). No GPU, no game. Run:
//   build\bin\palette_sortie_selftest.exe          (`-v`: the module's log too)
#include "palette_world.h"

namespace {

using rv::nstereo::RootLayout;
using rv::nstereo::TableBuilder;

double Seconds() {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return static_cast<double>(t.QuadPart) / static_cast<double>(f.QuadPart);
}

// ---- The AC's movement ------------------------------------------------------------------------------------------------

// How far the left hand's fingers are open. It is closed around what it holds from the start, and opens later (run67).
float g_opened = 0;
// A shot's recoil, 1 at the shot: the collar, the upper arm, the forearm and the hand (run72: the first shots of the sortie moved a
// bone of the collar that had moved with the chest until then).
float g_recoil = 0;

// Its joints at a moment. `life`: how much they swing (standing: a little).
Posed AcPose(const Rig& r, double t, float life, V3 at, float yaw, uint64_t seed) {
    Rng rng(seed);
    std::vector<Qs> local = r.rest;
    for (int i = 0; i < r.N(); ++i)
        if (r.names[i].starts_with("L_Finger")) local[i].q = vrik::QNorm(vrik::QMul(local[i].q, Turn({1, 0, 0}, g_opened)));
    for (int i = 0; i < r.N(); ++i) {
        const std::string& name = r.names[i];
        const std::string part = name[1] == '_' ? name.substr(2) : name;
        V3 axis = rng.Dir();
        const float speed = rng.Range(0.8f, 2.2f), phase = rng.Range(0, 6);
        float deg = 0;
        if (part == "UpperArm" || part == "ForeArm" || part == "Thigh" || part == "Calf") deg = 14;
        if (part == "Foot" || part == "ClavicleLink" || part == "ClavicleEX_A" || part == "UpArmTwist") deg = 6;
        if (name == "Root_Rot_XYZ" || name == "BD_Root" || name == "Spine" || name == "SpineLink" || name == "Neck" || name == "Head") deg = 4;
        if (part == "Hand" || name == "Root_L_Hand" || name == "Root_R_Hand") deg = 5;
        if (name == "Root") deg = 4 * life, local[i].t.y += 0.3f * life * static_cast<float>(std::sin(t * 3.1));  // the bob and the lean (run62: not `Master`'s)
        if (part == "Wrist" || part == "HandTwist") deg = 14, axis = {1, 0, 0};  // a roll, and its helper has the same
        if (name.starts_with("R_Finger") && name[8] != '0') deg = 8;             // the left fingers and the right thumb never move
        const bool roll = part == "Wrist" || part == "HandTwist";
        const float kick = part == "UpperArm" ? 9.0f : part == "ForeArm" ? 5.0f : part == "Hand" ? 7.0f : 0.0f;
        if (kick > 0 && g_recoil > 0) local[i].q = vrik::QNorm(vrik::QMul(local[i].q, Turn({0, 0, 1}, kick * g_recoil)));
        const float swing = deg * life * static_cast<float>(std::sin(t * (roll ? 1.3 : speed) + (roll ? (name[0] == 'L' ? 1.0 : 2.0) : phase)));
        local[i].q = vrik::QNorm(vrik::QMul(local[i].q, Turn(axis, swing)));
        // The collar's next bone stays with the chest while the link before it swings, but for a shot.
        if (part == "ClavicleLink")
            for (int k = i + 1; k < r.N(); ++k)
                if (r.names[k] == std::string("Offset_") + name[0] + "_Clavicle")
                    local[k].q = vrik::QNorm(vrik::QMul(Turn(axis, -swing), Turn({0.3f, 0.9f, 0.3f}, 11 * g_recoil)));
    }
    return PosedFrom(r, local, at, yaw);
}

// ---- What is drawn --------------------------------------------------------------------------------------------------------

struct Mesh {
    const char* name;
    PartOf part;          // one bone (-1: the AC's root matrix, a filler) and bind an entry
    uint32_t bufferBytes;
    int gap = -1;         // an entry that is no rigid matrix (a piece scaled away)
    uint64_t ib;
    std::vector<std::pair<uint32_t, uint32_t>> draws;  // (index count, first index)
    bool gun = false;     // its shader has another buffer before the bones
    bool enemy = false;
    const char* attach = nullptr;  // the bone its object matrix is on (a weapon's place); else the AC's root
};

struct Drawn {
    const Mesh* mesh = nullptr;
    uint64_t va = 0;
};
constexpr uint64_t kGunHomes = kGpuVa, kViewHomes = kGpuVa + 0xC000, kStaticHome = kGpuVa + 0xF000;  // in the GPU's own memory
constexpr int kGunSlots = 96, kViewSlots = 32;

constexpr uint64_t kSigView = 0xA000, kSigGun = 0xA100, kSigShadow = 0xB000, kSigScreen = 0xC000;
constexpr uint32_t kRing = 2u << 20;

struct Tally {
    int frames = 0;
    int ours = 0, game = 0, mixed = 0, wrong = 0;  // by frame
    int changes = 0;                               // from all the game's to all ours, or back
    int flashes = 0;                               // the player's, then some or all the game's for ten frames at most, then the player's
    int posed = 0;                                 // the player's by the VRIK body's own write into the pose (nothing written here)
    int odd = 0;                                   // ... that the game had taken back when it drew (run71: about one in sixteen)
    float worst = 0;
};

struct Sortie {
    const Rig& r;
    std::vector<Mesh> meshes;
    std::vector<uint8_t> upper;  // the bones the player's body moves: the spine and all it carries
    size_t ringAt = 0, tableAt = 0;
    int lists[4] = {};
    int frame = 0;
    double clock = 0, last = 0, joints = 0;
    V3 at{2.8f, 0, -25.6f}, before{2.8f, 0, -25.6f};
    float yaw = 20, heading = 0;
    float speed = 0, turn = 0;   // metres and degrees a second
    float enemyAway = 40;
    bool late = false;    // the module's threads are, and nobody waits for them
    bool fire = false;    // a shot every 0.3 s, whatever else goes on
    // The VRIK body's own write puts the player's arms into the pose as well (`posed`), in all frames but some, in which the game had
    // taken them back when it drew (`odd`): one in `oddEvery`. In those the game leaves the gun and the blade out of the view, which
    // its own arms have out of sight (`culls`).
    bool posed = false, odd = false, culls = true, written = false;
    int oddEvery = 16;
    int absent[2] = {}, theirs = 0;
    float slide = 0;
    double writtenAt = -1;
    // The frame before, for the draws that read its bones too (the motion vectors).
    std::unordered_map<std::string, std::vector<Xf>> gameLast, drawnLast, gameNow, drawnNow;
    std::unordered_map<std::string, uint64_t> homeLast, homeNow;
    struct Past {
        const Mesh* mesh;
        uint64_t va;
        bool kept;
    };
    std::vector<Past> past;
    int pastSeen[2] = {}, pastWrong[2] = {};
    bool pastGood = false;
    std::string pasts;  // the first wrong ones
    bool swing = false;   // a sword attack: the left arm and the chest through a big arc, written four times a frame (run65)
    bool locked = false;  // the game aims both arms, several times a frame
    float twist = -1, twisted = 0;  // the player's chest turned this far from the legs, within a third of a second (torso_limit 180); -1: a swing
    bool between = false;        // the frame is drawn half way between the last two poses, and places
    bool blind = false;          // the pose is never seen whole
    bool behind = false;         // the frame shows the pose, the place and the answer of the one before
    Posed newest, now, enemy;
    std::vector<Qs> answered, answeredBefore;
    Tally tally;
    int lastKind = 0;            // 1 all ours, 2 all the game's
    int enemyTouched = 0, othersTouched = 0;
    double firstOurs = -1;
    std::string firstWrong, wrongEntries, firstTouched, firstOther;
    std::unordered_map<std::string, int> left, leftNow;  // in frames with some of both: the meshes the game's bones were left in, by draws

    PartOf Mix(const std::vector<std::pair<const char*, int>>& list, V3 off, uint64_t own) const {
        // `own` 0: the rest pose's bind (the arms' moved by `off`); else a bind about the part's own origin.
        PartOf p;
        Rng rng(own + 3);
        for (const auto& [name, n] : list)
            for (int k = 0; k < n; ++k) {
                const int b = std::strcmp(name, "*") == 0 ? -1 : r.Find(name);
                p.bones.push_back(b);
                Xf ib;
                if (b >= 0) ib = own ? Rigid(Turn(rng.Dir(), rng.Range(0, 60)), rng.Dir() * 0.8f) : r.refInv[b];
                if (b >= 0 && !own) ib = Mul(Rigid({}, std::strstr(name, "_") ? off : V3{}), ib);
                p.ib.push_back(ib);
            }
        return p;
    }

    explicit Sortie(const Rig& rig) : r(rig) {
        upper.assign(static_cast<size_t>(r.N()), 0);
        for (int b : vrik::Subtree(r.parents, r.Find("Spine"))) upper[b] = 1;
        // The arms: the bones from the root to both hands, in the order the real part has them, then root matrices.
        std::vector<std::pair<const char*, int>> arms, core;
        for (const char* n : {"Master", "Root", "Root_Rot_XYZ", "BD_Root", "Spine", "Offset_SpineLink", "SpineLink", "Offset_Spine1", "Spine1",
                              "Offset_ClavicleLink"})
            arms.push_back({n, 1});
        core = arms;
        static std::vector<std::string> names;
        names.reserve(200);
        for (const char* side : {"L_", "R_"})
            for (const char* n : {"ClavicleLink", "Clavicle", "ArmJoint", "UpperArm", "ForeArm", "Wrist", "Hand", "Finger0", "Finger01", "Finger02",
                                  "Finger1", "Finger11", "Finger12", "Finger2", "Finger21", "Finger22", "Finger3", "Finger31", "Finger32", "Finger4",
                                  "Finger41", "Finger42", "UpArmTwist", "ClavicleEX_A"}) {
                const std::string s = side, b = n;
                if (b == "Clavicle") names.push_back("Offset_" + s + b), arms.push_back({names.back().c_str(), 1});
                if (b == "UpperArm" || b == "Hand") names.push_back("Root_" + s + b), arms.push_back({names.back().c_str(), 1});
                names.push_back(s + b);
                arms.push_back({names.back().c_str(), 1});
            }
        arms.push_back({"*", 42});
        core.push_back({"Spine1", 9});
        core.push_back({"L_ClavicleLink", 4});
        core.push_back({"R_ClavicleLink", 4});
        core.push_back({"Spine1", 60});
        core.push_back({"*", 11});
        std::vector<std::pair<const char*, int>> legs = {{"Master", 1}, {"Root", 1}, {"Pelvis", 1}};
        for (int i = 11; i < 51; ++i)
            if (i % 3 != 0) legs.push_back({r.names[i].c_str(), 1});
        legs.push_back({"*", 8});
        const std::vector<std::pair<const char*, int>> gun = {{"R_Weapon_00", 7}}, blade = {{"L_ForeArm", 8}, {"L_Wrist", 32}},
                                                       head = {{"Neck", 1}, {"Head", 4}};
        const V3 away{0.35f, 0.25f, 0.1f};
        meshes.push_back({"arms", Mix(arms, away, 0), 6144, -1, 0x255480000, {{41256, 0}, {18, 751416}, {5400, 41256}}});
        // One entry of it lies where another bone of the collar does in the rest pose, and moves as that does but for a shot.
        for (size_t i = 0; i < meshes.back().part.bones.size(); ++i)
            if (meshes.back().part.bones[i] == r.Find("Offset_L_Clavicle")) meshes.back().part.ib[i] = Mul(Rigid({}, away), r.refInv[r.Find("Offset_R_Clavicle")]);
        meshes.push_back({"core", Mix(core, {}, 0), 6144, -1, 0x255360000, {{26646, 0}, {9000, 26646}}});
        meshes.push_back({"legs", Mix(legs, {}, 0), 3072, -1, 0x2558B0000, {{74082, 0}, {54, 752112}}});
        meshes.push_back({"gun", Mix(gun, {}, 77), 512, -1, 0x2556A0000, {{15990, 0}, {3000, 15990}, {600, 18990}}, true});
        meshes.push_back({"blade", Mix(blade, {}, 78), 3072, 32, 0x255620000, {{3456, 210688}, {1200, 0}}});
        meshes.push_back({"head", Mix(head, {}, 0), 512, -1, 0x255700000, {{8000, 0}}});
        meshes.push_back({"another mech's arms", meshes[0].part, 6144, -1, 0x255480000, {{41256, 0}, {5400, 41256}}, false, true});
        meshes.push_back({"another mech's gun", meshes[3].part, 512, -1, 0x2556A0000, {{15990, 0}, {600, 18990}}, true, true});
        for (Mesh& m : meshes) {
            if (m.gun) m.attach = "R_Weapon_00";
            if (std::strcmp(m.name, "blade") == 0) m.attach = "L_Wrist";
        }
        auto table = [&](uint64_t sig, unsigned cbvs, unsigned textures) {
            RootLayout& l = g_rootLayouts[sig];
            l.params.resize(2);
            TableBuilder t(&l.params[1]);
            t.Range(true, cbvs, 0);
            t.Range(false, textures, rv::nstereo::kToTheEnd);
        };
        table(kSigView, 5, 6);
        table(kSigGun, 6, 5);
        table(kSigShadow, 2, 2);
        table(kSigScreen, 1, 3);
    }

    uint64_t Take(uint32_t bytes) {
        bytes = (bytes + 255) & ~255u;
        if (ringAt + bytes > kRing) ringAt = 0;
        const uint64_t va = kUploadVa + ringAt;  // what an earlier frame left there stays
        ringAt += bytes;
        return va;
    }
    static void PutAt(uint64_t va, const Xf& x) {
        float m[12];
        Pack(x, Layout::Cols3, m);
        std::memcpy(g_upload + (va - kUploadVa), m, sizeof(m));
    }

    // The matrix of the model as a whole: one more of the draw's constants, which moves with the bone the part hangs on.
    Xf ObjectOf(const Mesh& m, const std::vector<Qs>& model) const {
        return m.attach ? Mul(rv::body::FromQs(model[r.Find(m.attach)]), RootOf(m)) : RootOf(m);
    }
    Xf RootOf(const Mesh& m) const { return SpaceXf(Space::World, m.enemy ? *enemy.pose : *now.pose, Xf{}); }
    // An entry of the mesh with the bones where `model` has them.
    Xf Entry(const Mesh& m, size_t i, const std::vector<Qs>& model) const {
        const int b = m.part.bones[i];
        // A gun's slide has a movement of its own on the hand, at each shot (run72: 4.8 cm, entries 2 to 4).
        if (m.gun && !m.enemy && i >= 2 && i <= 4 && slide > 0)
            return Mul(Mul(Mul(m.part.ib[i], Rigid({}, V3{0, 0.02f, -0.12f} * slide)), rv::body::FromQs(model[b])), RootOf(m));
        return b < 0 ? RootOf(m) : Predict(m.part.ib[i], rv::body::FromQs(model[b]), RootOf(m));
    }

    // ---- One frame -----------------------------------------------------------------------------------------------------

    void Move(double dt) {
        joints += dt * (speed > 1 ? 1.0 : 0.6);
        yaw += turn * static_cast<float>(dt);
        heading += turn * 0.6f * static_cast<float>(dt);
        before = at;
        at = at + V3{std::sin(heading / kDeg), 0, std::cos(heading / kDeg)} * (speed * static_cast<float>(dt));
    }

    // The frame's pose with the game's own aim: each arm turned at the shoulder and the elbow.
    Posed Aimed(int step) {
        Posed p = AcPose(r, joints, 1, at, yaw, 9);
        for (int side = 0; side < 2; ++side) {
            const std::string s = side ? "R_" : "L_";
            const float deg = (side ? 1.0f : -1.0f) * (60.0f + static_cast<float>((frame * 7 + step * 13) % 31)) * (step % 2 ? 1.0f : -1.0f);
            vrik::TurnSubtree(&p.model, r.parents, r.Find((s + "UpperArm").c_str()), Turn({0.6f, 0.8f, 0}, deg), true);
            vrik::TurnSubtree(&p.model, r.parents, r.Find((s + "ForeArm").c_str()), Turn({1, 0, 0}, deg * 0.5f), true);
        }
        for (int b = 0; b < r.N(); ++b) p.pose->model[b] = rv::body::FromQs(p.model[b]);
        return p;
    }

    // The game's sword attack: twice a second the arm goes through 260 degrees and the chest through 70, whatever our hand does.
    Posed Swung(int step) {
        Posed p = AcPose(r, joints, 1, at, yaw, 9);
        const float way = static_cast<float>(std::fmod(clock + step * 0.002, 0.5) * 2.0);
        vrik::TurnSubtree(&p.model, r.parents, r.Find("Spine"), Turn({0, 1, 0}, -35 + 70 * way), true);
        vrik::TurnSubtree(&p.model, r.parents, r.Find("L_UpperArm"), Turn({0.3f, 0.95f, 0}, -130 + 260 * way), true);
        vrik::TurnSubtree(&p.model, r.parents, r.Find("L_ForeArm"), Turn({1, 0, 0}, 40 - 80 * way), true);
        for (int b = 0; b < r.N(); ++b) p.pose->model[b] = rv::body::FromQs(p.model[b]);
        return p;
    }
    Posed Animated(int step) { return swing ? Swung(step) : Aimed(step); }

    // The player's chest, arms and wrists on the last whole pose (the frame's own is still being blended).
    void Solve(const Posed& from) {
        answeredBefore = answered;
        answered = from.model;
        const double t = clock;
        auto swing = [&](double rate, float mid, float by) { return mid + by * static_cast<float>(std::sin(t * rate)); };
        const float step = std::min(600.0f * 0.008f, std::abs(twist - twisted));
        if (twist >= 0) twisted += twist > twisted ? step : -step;
        vrik::TurnSubtree(&answered, r.parents, r.Find("Spine"), Turn({0, 1, 0}, twist < 0 ? swing(0.5, 10, 60) : twisted), true);
        vrik::TurnSubtree(&answered, r.parents, r.Find("Spine"), Turn({1, 0, 0}, swing(0.6, 5, 5)), true);  // the chest leans after the hands
        for (int side = 0; side < 2; ++side) {
            const std::string p = side ? "R_" : "L_";
            vrik::TurnSubtree(&answered, r.parents, r.Find((p + "UpperArm").c_str()), Turn({1, 0, 0}, swing(0.9 + side * 0.2, -40, 25)), true);
            vrik::TurnSubtree(&answered, r.parents, r.Find((p + "ForeArm").c_str()), Turn({0, 1, 0}, swing(1.1, side ? 35.0f : -35.0f, 20)), true);
            vrik::TurnSubtree(&answered, r.parents, r.Find((p + "Wrist").c_str()), Turn({0, 0, 1}, swing(1.4, 45, 20)), true);
            // Free reach (body/VrikFrame.h): the shoulder joint comes along by up to 0.45 m, and the arm grows, forearm and wrist.
            auto shift = [&](const char* bone, V3 by) {
                const int b = r.Find((p + bone).c_str());
                if (b < 0) return;
                for (int under : vrik::Subtree(r.parents, b)) answered[under].t = answered[under].t + by;
            };
            shift("ArmJoint", V3{0.1f, 0.25f, -0.36f} * (0.5f + swing(0.7, 0, 0.5f)));
            shift("ForeArm", V3{0.05f, -0.1f, -0.3f} * (0.5f + swing(0.8, 0, 0.5f)));
            shift("Wrist", V3{0, -0.05f, -0.3f} * (0.5f + swing(0.8, 0, 0.5f)));
        }
        std::lock_guard lock(g_answerMutex);
        g_answer.frame = kick + 1;
        ++g_answer.count;
        g_answer.bones = r.N();
        std::fill(std::begin(g_answer.moved), std::end(g_answer.moved), uint8_t{0});
        for (int b = 0; b < r.N(); ++b)
            if (upper[b]) g_answer.moved[b] = rv::vrik::kMovedModel;
        std::copy(from.model.begin(), from.model.end(), g_answer.game);
        std::copy(answered.begin(), answered.end(), g_answer.solved);
        g_haveAnswer = true;
    }

    uint64_t kick = 0;
    uint32_t lastReads = 0;
    void Seen() {  // the module's thread has had a look since (a busy machine may not have let it run)
        const uint32_t from = g_poseReads.load();
        if (from == lastReads) return;
        lastReads = from;
        for (int i = 0; i < 100 && g_poseReads.load() - from < 4; ++i) Sleep(1);
    }

    bool Say(int list, int kind, uint64_t a = 0, uint64_t b = 0, uint64_t c = 0) { return g_event(&lists[list], kind, a, b, c); }

    // A draw's own table: its constant buffers, then its textures, behind the last draw's.
    void Bind(int list, uint64_t sig, const std::vector<std::pair<uint64_t, uint32_t>>& cbvs, unsigned textures) {
        const UINT n = static_cast<UINT>(cbvs.size()) + textures;
        for (size_t i = 0; i < cbvs.size(); ++i) {
            const D3D12_CONSTANT_BUFFER_VIEW_DESC d{cbvs[i].first, cbvs[i].second};
            rv::palette::OnCbv(&d, {g_making.cpu + i * kInc});
        }
        for (unsigned k = 0; k < textures; ++k) rv::palette::OnSrv(nullptr, nullptr, {g_making.cpu + (cbvs.size() + k) * kInc});
        if (tableAt + n > kDescriptors) tableAt = 0;
        rv::palette::OnCopyDescriptor(n, {g_visible.cpu + tableAt * kInc}, {g_making.cpu});
        if (sig != boundSig) Say(list, rv::listmirror::kPalGfxRootSig, sig);
        boundSig = sig;
        Say(list, rv::listmirror::kPalGfxTable, 1, g_visible.gpu + tableAt * kInc);
        tableAt += n;
    }
    uint64_t boundSig = 0;

    // The constants of a draw that are no palette: some have a unit vector or two in them.
    uint64_t Constants(uint32_t bytes) {
        const uint64_t va = Take(bytes);
        float* f = reinterpret_cast<float*>(g_upload + (va - kUploadVa));
        for (uint32_t i = 0; i < bytes / 4; ++i) f[i] = i % 5 == 0 ? 1.0f : 0.13f * static_cast<float>((i * 7 + frame) % 11);
        return va;
    }

    // The player's own is left out for a while, as what is out of the picture is, and another mech has the same (run72: the log then
    // counted "some of both", for a part that was not drawn).
    const char* leftOut = nullptr;
    void DrawMesh(int list, const Mesh& m, bool shadow, std::vector<Drawn>* drawn) {
        if (leftOut && !m.enemy && std::strcmp(m.name, leftOut) == 0) {
            Mesh theirs = m;
            theirs.enemy = true;
            theirs.name = "another mech's blade";
            static std::vector<std::unique_ptr<Mesh>> kept;
            if (kept.empty()) kept.push_back(std::make_unique<Mesh>(theirs));
            return DrawMesh(list, *kept[0], shadow, drawn);
        }
        if (culled && !shadow && m.attach && !m.enemy) return;
        const std::string whole = m.name;
        for (const auto& [count, first] : m.draws) {
            const uint64_t built = Take(m.bufferBytes), bones = built;
            for (size_t i = 0; i < m.part.bones.size(); ++i) {
                Xf e = Entry(m, i, m.enemy ? enemy.model : now.model);
                if (static_cast<int>(i) == m.gap) e.r0 = e.r1 = e.r2 = V3{};
                PutAt(bones + i * 0x30, e);
            }
            const uint64_t object = Take(512);  // the AC's root matrix, then other constants
            std::memset(g_upload + (object - kUploadVa), 0, 512);
            PutAt(object, ObjectOf(m, m.enemy ? enemy.model : now.model));
            if (m.attach && !m.enemy) objects.push_back({&m, object});
            // One of the gun's reads its bones from the GPU's own memory, at another address each time: a copy fills it, in a list
            // that is submitted before all the others.
            uint64_t bound = bones;
            if (homes && m.gun && !m.enemy && shadow && list == 1 && first == 0) {
                bound = kGunHomes + static_cast<uint64_t>(frame % kGunSlots) * 512;
                Copy(bound, bones, 512);
            }
            std::vector<std::pair<uint64_t, uint32_t>> cb = {{object, 512}, {bound, m.bufferBytes}};
            if (!shadow) {
                const std::pair<uint64_t, uint32_t> material{Constants(512), 512};
                if (m.gun) cb.insert(cb.begin() + 1, {Constants(512), 512});
                const uint64_t two = Take(256);
                PutAt(two, ObjectOf(m, m.enemy ? enemy.model : now.model));
                PutAt(two + 0x30, ObjectOf(m, m.enemy ? enemy.model : now.model));
                cb.push_back(material);
                cb.push_back({two, 256});
                // The bones of the frame before: where that frame had them, or built once more from the game's own copy.
                uint64_t old = bones;
                const bool arm = whole == "arms" || (m.attach && !m.enemy);
                if (arm && !homeNow.count(whole)) {
                    homeNow[whole] = bones;
                    for (size_t i = 0; i < m.part.bones.size(); ++i) gameNow[whole].push_back(Entry(m, i, now.model));
                    if (gameLast.count(whole)) {
                        const bool kept = frame / 50 % 2 == 0;
                        if (kept) old = homeLast[whole];
                        else {
                            old = Take(m.bufferBytes);
                            for (size_t i = 0; i < m.part.bones.size(); ++i) {
                                Xf e = gameLast[whole][i];
                                if (static_cast<int>(i) == m.gap) e.r0 = e.r1 = e.r2 = V3{};
                                PutAt(old + i * 0x30, e);
                            }
                        }
                        past.push_back({&m, old, kept});
                    }
                }
                cb.push_back({old, m.bufferBytes});
            }
            Say(list, rv::listmirror::kPalIndexBuffer, m.ib);
            Bind(list, shadow ? kSigShadow : m.gun ? kSigGun : kSigView, cb, shadow ? 2 : m.gun ? 5 : 6);
            Say(list, rv::listmirror::kPalDrawIndexed, count, first, 1);
            drawn->push_back({&m, bound});
            // The same mesh again in another pass of the game's, whose shader has something else where the bones are bound: constants in
            // the GPU's own memory, filled for this frame or once and for all (run67: two draws a frame, of any of the parts).
            if (homes && !m.enemy && (frame * 7 + list * 13 + ++extra) % 23 == 0) {
                uint64_t other = kStaticHome;
                if (extra % 6) {
                    other = kViewHomes + static_cast<uint64_t>(viewAt++ % kViewSlots) * 256;
                    const uint64_t from = Constants(256);
                    PutAt(from, Rigid(Turn({0, 1, 0}, yaw + 11), at + V3{0, 9, 14}));  // a camera's
                    Copy(other, from, 256);
                }
                cb[m.gun && !shadow ? 2 : 1] = {other, 256};
                Bind(list, shadow ? kSigShadow : m.gun ? kSigGun : kSigView, cb, shadow ? 2 : m.gun ? 5 : 6);
                Say(list, rv::listmirror::kPalDrawIndexed, count, first, 1);
            }
        }
    }
    // A copy into the GPU's own memory: in the list that goes first, done once that is submitted.
    void Copy(uint64_t dst, uint64_t src, uint32_t bytes) {
        Say(3, rv::listmirror::kPalCopyBuffer, dst, src, bytes);
        copies.push_back({dst, src, bytes});
    }
    struct Copied {
        uint64_t dst, src;
        uint32_t bytes;
    };
    std::vector<Copied> copies;
    std::vector<Drawn> objects;  // the weapons' own places, as drawn
    bool homes = true, everHeld = false;
    void (*midFrame)() = nullptr;  // once, between two passes of the next frame
    int extra = 0, viewAt = 0;
    bool culled = false, another = false;
    static const uint8_t* Bytes(uint64_t va) { return va >= kGpuVa ? g_gpu + (va - kGpuVa) : g_upload + (va - kUploadVa); }
    void DrawScenery(int list, int k, bool shadow) {
        const uint64_t object = Take(256);
        std::memset(g_upload + (object - kUploadVa), 0, 256);
        PutAt(object, Rigid(Turn({0, 1, 0}, 31.0f * static_cast<float>(k)), at + V3{static_cast<float>(k % 17) * 9 - 70, 0, static_cast<float>(k % 13) * 11 - 60}));
        std::vector<std::pair<uint64_t, uint32_t>> cb = {{object, 256}, {Constants(256), 256}};
        if (!shadow) cb.push_back({Constants(512), 512}), cb.push_back({Constants(256), 256});
        Say(list, rv::listmirror::kPalIndexBuffer, 0x300000000ull + static_cast<uint64_t>(k) * 0x10000);
        Bind(list, shadow ? kSigShadow : kSigView, cb, shadow ? 2 : 6);
        Say(list, rv::listmirror::kPalDrawIndexed, 600 + static_cast<uint64_t>(k) * 6, 0, 1);
    }

    void Frame() {
        using namespace rv::listmirror;
        ++frame;
        const double t = Seconds(), dt = last > 0 ? std::min(t - last, 0.05) : 0.008;
        last = t;
        clock += dt;
        const float life = speed > 1 ? 1.0f : 0.35f;
        const double jointsBefore = joints;
        Move(dt);
        const Posed old = newest;
        g_recoil = fire ? static_cast<float>(std::exp(-std::fmod(clock, 0.3) / 0.06)) : swing ? static_cast<float>(std::abs(std::sin(clock * 6))) : 0.0f;
        // The left hand opens after five seconds; the bend is drawn a quarter of a second before the pose we read has it.
        const float ahead = 35 * std::clamp(static_cast<float>(clock - 5.0) / 0.4f, 0.0f, 1.0f);
        g_opened = 35 * std::clamp(static_cast<float>(clock - 5.25) / 0.4f, 0.0f, 1.0f);
        if (homes && frame % 40 == 0) {  // a frame of the game's that is never drawn: two camera writes
            WriteGame(r, AcPose(r, (joints + jointsBefore) * 0.5, life, (at + before) * 0.5f, yaw - turn * static_cast<float>(dt) * 0.5f, 9), yaw);
            rv::palette::Kick(++kick);
        }
        newest = AcPose(r, joints, life, at, yaw, 9);
        now = between ? AcPose(r, (joints + jointsBefore) * 0.5, life, (at + before) * 0.5f, yaw - turn * static_cast<float>(dt) * 0.5f, 9) : newest;
        if (ahead != g_opened && !between && !behind) {
            const float seen = std::exchange(g_opened, ahead);
            now = AcPose(r, joints, life, at, yaw, 9);
            g_opened = seen;
        }
        if (behind && old.pose) now = old;
        enemy = AcPose(r, clock + 3, 1, at + V3{enemyAway, 0, 3}, 200 - yaw, 9);
        WriteGame(r, newest, yaw);
        WriteHalf(r, newest);  // at the camera write the pose is not finished
        Solve(old.pose ? old : newest);
        rv::palette::Kick(++kick);
        if (locked || swing) {
            // A lock: the game writes both arms two to four times a frame, 60 to 90 degrees from the pose before. The one it draws
            // is the last, and it is there for a moment only (our thread may see it or not).
            for (int k = 0, n = swing ? 4 : 2 + frame % 3; k < n; ++k) {
                newest = now = Animated(k);
                WriteGame(r, newest, yaw);
                if (k + 1 < n || frame % 4 == 0) Sleep(1);
            }
            WriteGame(r, Animated(5), yaw);
            Sleep(1);
        } else if (!blind) {
            Sleep(1);
            WriteGame(r, newest, yaw);
            if (!late) Seen();
        }
        // The VRIK body writes the arms into the pose itself all the time (body/Vrik.cpp `at pose`): the game takes them back several
        // times a frame, and draws its own in the odd one.
        odd = frame % oddEvery == oddEvery / 2;
        posed = !odd && g_held.load() != 1;
        everHeld |= g_held.load() == 1;
        if (posed) {
            Posed ours = now;
            ours.pose = std::make_shared<Pose>(*now.pose);
            const std::vector<Qs>& in = behind && !answeredBefore.empty() ? answeredBefore : answered;
            for (int b = 0; b < r.N(); ++b)
                if (upper[b]) ours.model[b] = in[b], ours.pose->model[b] = rv::body::FromQs(in[b]);
            if (!behind && !between) WriteGame(r, ours, yaw);
            else {  // (what is in memory is the newest frame's)
                Posed late_ = newest;
                late_.pose = std::make_shared<Pose>(*newest.pose);
                for (int b = 0; b < r.N(); ++b)
                    if (upper[b]) late_.model[b] = answered[b], late_.pose->model[b] = rv::body::FromQs(answered[b]);
                WriteGame(r, late_, yaw);
            }
            now = ours;
        }
        slide = g_recoil;
        Sleep(2);

        std::vector<Drawn> drawn[3];
        copies.clear();
        objects.clear();
        past.clear();
        std::swap(gameLast, gameNow), std::swap(drawnLast, drawnNow), std::swap(homeLast, homeNow);
        gameNow.clear(), drawnNow.clear(), homeNow.clear();
        culled = culls && odd;
        Say(3, kPalReset);
        for (int list = 0; list < 3; ++list) {  // two shadow cascades, the view
            const bool shadow = list < 2;
            boundSig = 0;
            Say(list, kPalReset);
            Say(list, kPalTargets, shadow ? 0 : 3, shadow ? 0 : 50, shadow ? 2 : 1);
            size_t next = 0;
            for (int k = 0; k < (shadow ? 40 : 120); ++k) {
                // The AC's draws lie among the scenery's, at another place every few frames.
                if ((k + frame / 7) % (shadow ? 5 : 15) == 0 && next < meshes.size()) DrawMesh(list, meshes[next++], shadow, &drawn[list]);
                DrawScenery(list, (k * 3 + frame / 40) % 240, shadow);
                if (!shadow && k % 30 == 0) {
                    Bind(list, kSigScreen, {{Constants(256), 256}}, 3);  // a full-screen triangle
                    Say(list, kPalPipeline, 0x7C253560);
                    Say(list, kPalDraw, 3, 0, 1);
                }
            }
            for (; next < meshes.size(); ++next) DrawMesh(list, meshes[next], shadow, &drawn[list]);
        }
        for (int list : {3, 0, 1, 2}) {
            ID3D12CommandList* l = reinterpret_cast<ID3D12CommandList*>(&lists[list]);
            rv::palette::OnEcl(1, &l);
            for (const Copied& c2 : copies)
                if (list == 3) std::memcpy(g_gpu + (c2.dst - kGpuVa), g_upload + (c2.src - kUploadVa), c2.bytes);
            if (list == 3 && midFrame) {  // the copies are with the GPU (one of the gun's palettes), the passes are not
                std::exchange(midFrame, nullptr)();
                another = true;
                Sleep(60);
            }
        }
        Judge(drawn);
        if (std::exchange(another, false)) written = false, writtenAt = -1;
        rv::palette::OnPresent();
        Sleep(2);
    }

    // Every draw of the frame against the pose it should show.
    void Judge(const std::vector<Drawn> (&drawn)[3]) {
        std::vector<Qs> solved = now.model;
        for (int b = 0; b < r.N(); ++b)
            if (upper[b]) solved[b] = (behind && !answeredBefore.empty() ? answeredBefore : answered)[b];
        // A finger goes with its hand; its bend may be the answer's or the drawn one.
        std::vector<Qs> carried = solved;
        for (const char* side : {"L_", "R_"}) {
            const int hand = r.Find((std::string(side) + "Hand").c_str());
            for (int b : vrik::Subtree(r.parents, hand)) carried[b] = vrik::Mul(solved[hand], vrik::LocalFromModel(now.model[hand], now.model[b]));
        }
        // The bones between the chest and the arm never move against each other in the game's own animation, so nothing it draws tells an
        // entry of the collar's from one of the shoulder joint's. The answer moves that joint alone (free reach): the collar's go with
        // it or stay, and both are taken for right.
        std::vector<Qs> alone = solved, along = solved;
        std::vector<uint8_t> collar(static_cast<size_t>(r.N()), 0);
        for (const char* side : {"L_", "R_"}) {
            const int joint = r.Find((std::string(side) + "ArmJoint").c_str()), link = r.Find((std::string(side) + "ClavicleLink").c_str());
            const int arm = r.Find((std::string(side) + "UpperArm").c_str());
            if (joint < 0 || link < 0 || arm < 0) continue;
            for (int b = r.parents[arm], guard = 0; b >= 0 && guard < 12; b = b == link ? -1 : r.parents[b], ++guard) {
                collar[b] = 1;
                along[b] = vrik::Mul(solved[joint], vrik::LocalFromModel(now.model[joint], now.model[b]));
                alone[b] = vrik::Mul(solved[link], vrik::LocalFromModel(now.model[link], now.model[b]));
            }
        }
        for (const Drawn& d : objects) {  // seen or not (its shader has the bones), it is never at a third place
            float f[12];
            std::memcpy(f, Bytes(d.va), sizeof(f));
            const Xf got = Unpack(f, Layout::Cols3);
            const bool same = Close(got, ObjectOf(*d.mesh, now.model), 1e-8f, 1e-4f), right = Close(got, ObjectOf(*d.mesh, solved), F2OfDeg(6.0f), 0.25f);
            ++(same ? objectsLeft : right ? objectsOurs : objectsWrong);
        }
        int ours = 0, game = 0, wrong = 0, headGame = 0, headOurs = 0;
        for (const auto& pass : drawn)
            for (const Drawn& d : pass) {
                const Mesh& m = *d.mesh;
                bool same = true, right = true, moved = false;
                for (size_t i = 0; i < m.part.bones.size(); ++i) {
                    if (static_cast<int>(i) == m.gap) continue;
                    float f[12];
                    std::memcpy(f, Bytes(d.va) + i * 0x30, sizeof(f));
                    const Xf got = Unpack(f, Layout::Cols3), was = Entry(m, i, m.enemy ? enemy.model : now.model);
                    same &= Close(got, was, 1e-8f, 1e-4f);
                    if (m.enemy || m.part.bones[i] < 0 || !upper[m.part.bones[i]]) continue;
                    moved = true;
                    // The vertices a bone moves lie within a metre or two of it: 6 degrees and 25 cm are not seen for a frame.
                    const Xf want = Entry(m, i, solved);
                    if (Close(got, Entry(m, i, carried), F2OfDeg(6.0f), 0.25f)) continue;
                    if (collar[m.part.bones[i]] && (Close(got, Entry(m, i, along), F2OfDeg(6.0f), 0.25f) || Close(got, Entry(m, i, alone), F2OfDeg(6.0f), 0.25f))) continue;
                    const float off = Apart(got, want) + std::sqrt(AxesF2(got, want));
                    tally.worst = std::max(tally.worst, same ? 0.0f : off);
                    if (!Close(got, want, F2OfDeg(6.0f), 0.25f)) {
                        right = false;
                        if (!same && firstWrong.empty()) {
                            char s[300];
                            std::snprintf(s, sizeof(s), "frame %d, %s, entry %zu %s: %.2f deg, %.3f m off at %.0f m/s (%.2f deg, %.3f m from the game's%s)", frame, m.name, i,
                                          r.names[m.part.bones[i]].c_str(), DegOfF2(AxesF2(got, want)), Apart(got, want), speed, DegOfF2(AxesF2(got, was)), Apart(got, was),
                                          g_held.load() == 1 ? "" : ", the pose not held");
                            firstWrong = s;
                            wrongEntries.clear();
                        }
                        if (!same && wrongEntries.size() < 1200 && firstWrong.find("frame " + std::to_string(frame) + ",") == 0) {
                            char s[120];
                            std::snprintf(s, sizeof(s), " %s %zu %s %.1f/%.2f;", m.name, i, r.names[m.part.bones[i]].c_str(), DegOfF2(AxesF2(got, want)), Apart(got, want));
                            wrongEntries += s;
                        }
                    }
                }
                if (m.enemy && !same && firstTouched.empty()) {
                    char s[160];
                    std::snprintf(s, sizeof(s), "frame %d, %.1f s, %s, the player at %.0f m/s, %.0f deg/s, the other mech %.0f m away", frame, clock, m.name, speed, turn, enemyAway);
                    firstTouched = s;
                }
                if (!m.enemy && moved && same && !posed) ++leftNow[m.name];
                if (m.enemy) enemyTouched += same ? 0 : 1;
                else if (!moved) {
                    othersTouched += same ? 0 : 1;
                    if (!same && firstOther.empty()) {
                        for (size_t i = 0; i < m.part.bones.size() && firstOther.empty(); ++i) {
                            float f[12];
                            std::memcpy(f, g_upload + (d.va - kUploadVa) + i * 0x30, sizeof(f));
                            const Xf got = Unpack(f, Layout::Cols3), was = Entry(m, i, now.model);
                            if (Close(got, was, 1e-8f, 1e-4f)) continue;
                            char s[200];
                            std::snprintf(s, sizeof(s), "frame %d, %.1f s, %s at +0x%llX, entry %zu: %.2f deg, %.3f m off%s", frame, clock, m.name,
                                          static_cast<unsigned long long>(d.va - kUploadVa), i, DegOfF2(AxesF2(got, was)), Apart(got, was), late ? ", late" : "");
                            firstOther = s;
                        }
                    }
                }
                else if (std::strcmp(m.name, "head") == 0 && same && !headJoined && !posed) ++headGame;
                else ++(same ? (posed && right ? ours : game) : right ? ours : wrong), headOurs += std::strcmp(m.name, "head") == 0;
            }
        ++tally.frames;
        if (ours && game)
            for (const auto& [name, n] : leftNow) left[name] += n;
        leftNow.clear();
        // The head's own palette is not waited for long (run67: never found in the game). Till it is known the head stays the game's on
        // the player's shoulders: counted by itself. Once it was written it has to stay, as the rest.
        const int kind = wrong ? 0 : ours && !game ? 1 : game && !ours ? 2 : 0;
        if (odd && kind == 1 && !written) written = true, writtenAt = clock;  // (in the others nobody can tell who wrote them)
        if (!written) ++tally.posed;
        if (odd && kind == 2 && !written) {  // not learned yet: the odd frame of the VRIK body's own write
            ++tally.odd;
            lastWhole = lastWhole >= 0 ? frame : lastWhole;
            return;
        }
        if (written && culled) ++absent[0], ++absent[1];
        if (written && !culled && leftOut) ++theirs;
        // The frame before's bones, as that frame drew them. (Standing, one frame's lie where the next one's do.)
        for (const auto& [name, va] : homeNow) {
            const Mesh* m = nullptr;
            for (const Mesh& x : meshes)
                if (name == x.name) m = &x;
            for (size_t i = 0; m && i < m->part.bones.size(); ++i) {
                float f[12];
                std::memcpy(f, Bytes(va) + i * 0x30, sizeof(f));
                drawnNow[name].push_back(Unpack(f, Layout::Cols3));
            }
        }
        if (kind == 1 && written && pastGood && speed > 5 && !behind && !between)
            for (const Past& x : past) {
                if (!drawnLast.count(x.mesh->name)) continue;
                bool good = true;
                for (size_t i = 0; i < x.mesh->part.bones.size() && good; ++i) {
                    if (static_cast<int>(i) == x.mesh->gap) continue;
                    float f[12];
                    std::memcpy(f, Bytes(x.va) + i * 0x30, sizeof(f));
                    const Xf got = Unpack(f, Layout::Cols3), want = drawnLast[x.mesh->name][i];
                    if (Close(got, want, F2OfDeg(4.0f), 0.10f)) continue;
                    good = false;
                    if (std::count(pasts.begin(), pasts.end(), '\n') < 12) {
                        char s[260];
                        std::snprintf(s, sizeof(s), "\n        frame %d, %.2f s, %s, entry %zu %s, %s: %.2f deg, %.3f m off at %.0f m/s%s", frame, clock, x.mesh->name, i,
                                      x.mesh->part.bones[i] < 0 ? "-" : r.names[x.mesh->part.bones[i]].c_str(), x.kept ? "kept" : "built again",
                                      DegOfF2(AxesF2(got, want)), Apart(got, want), speed, odd ? ", odd" : "");
                        pasts += s;
                    }
                }
                ++pastSeen[x.kept], pastWrong[x.kept] += !good;
            }
        pastGood = kind == 1 && written;
        headAlone += headGame && ours;
        headJoined |= headOurs && !headGame;  // all its draws (one pass's palette may be found before another's)
        headEver |= headJoined;
        if (kind == 2) headJoined = false;
        if (kind == 1) {
            if (lastWhole >= 0 && frame - lastWhole > 1 && frame - lastWhole <= 11) {
                ++tally.flashes;
                if (++flashSaid <= 12) std::printf("      A FLASH: frames %d to %d, %.2f s, %.0f m/s\n", lastWhole + 1, frame - 1, clock, speed);
            }
            lastWhole = frame;
        }
        tally.ours += kind == 1;
        tally.game += kind == 2;
        if ((kind == 2 && lastKind == 1) || (!wrong && kind == 0 && ours && ++mixedSaid <= 3))
            std::printf("      frame %d, %.2f s: %s\n", frame, clock, kind == 2 ? "all the game's again" : "the player's and the game's");
        tally.mixed += !wrong && kind == 0;
        tally.wrong += wrong > 0;
        if (kind && kind != lastKind) tally.changes += lastKind != 0;
        if (kind) lastKind = kind;
        if (kind == 1 && firstOurs < 0) firstOurs = clock;
        secondOurs += ours, secondGame += game, secondWrong += wrong, ++secondFrames;
    }
    int objectsOurs = 0, objectsLeft = 0, objectsWrong = 0;
    int lastWhole = -1, flashSaid = 0;
    bool headJoined = false, headEver = false;
    int headAlone = 0;  // frames in which the head was the game's and the arms the player's, before it was known
    int mixedSaid = 0, secondOurs = 0, secondGame = 0, secondWrong = 0, secondFrames = 0;

    void Run(double seconds, float metres, float degrees) {
        speed = metres;
        turn = degrees;
        const double until = clock + seconds;
        double tell = clock + 1;
        while (clock < until) {
            Frame();
            if (clock < tell && clock < until) continue;
            tell += 1;
            std::printf("      %5.1f s, %3.0f m/s, %4.0f deg/s: %3d frames; draws of the arms, the chest and the guns: %4d the player's, %4d the game's, %d wrong\n",
                        clock, speed, turn, secondFrames, secondOurs, secondGame, secondWrong);
            secondOurs = secondGame = secondWrong = secondFrames = 0;
        }
    }
    Tally Since(const Tally& t) const {
        Tally d = tally;
        d.posed -= t.posed, d.odd -= t.odd;
        d.frames -= t.frames, d.ours -= t.ours, d.game -= t.game, d.mixed -= t.mixed, d.wrong -= t.wrong, d.changes -= t.changes, d.flashes -= t.flashes;
        return d;
    }
};

void SayTally(const char* what, const Tally& t) {
    std::printf("      %s: %d frames: %d all the player's (%d frames before the palettes were known, %d odd ones among them the game took back), %d all the game's, %d MIXED, %d with a wrong draw, %d FLASHES; changed over %d times\n", what, t.frames, t.ours, t.posed, t.odd, t.game,
                t.mixed, t.wrong, t.flashes, t.changes);
}

}  // namespace

int main(int argc, char** argv) {
    g_verbose = argc > 1 && std::strcmp(argv[1], "-v") == 0;
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_file = path;
    g_file.resize(g_file.find_last_of(L"\\/") + 1);
    g_file += rv::palette::kFile;
    OneAtATime();
    timeBeginPeriod(1);

    const Rig r = argc > 1 && std::strncmp(argv[argc - 1], "-bones", 6) == 0 ? WithParts(MakeAcRig(), std::atoi(argv[argc - 1] + 6)) : MakeAcRig();  // (`-bones304`: by hand)
    BuildWorld(r);
    Sortie s(r);
    rv::palette::SetPoseHold(&Hold);
    rv::palette::SetDrawnHere(&DrawnHere);
    rv::palette::SetArmSource(&LatestAnswer);
    Words("arms");
    rv::palette::Start();
    Check(rv::palette::Armed() && g_event, "armed");
    g_making.cpu = 0x10000000;
    g_visible.cpu = 0x20000000;
    g_visible.gpu = 0x500000000ull;
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    hd.NumDescriptors = kDescriptors;
    rv::palette::OnHeap(&g_making, hd, kInc);
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    rv::palette::OnHeap(&g_visible, hd, kInc);
    g_gate = true;

    // `-learn`: only the learning with the threads late, to see it many times.
    // (`-late`: and they stay so for a minute.)
    const bool stays = argc > 1 && std::strcmp(argv[argc - 1], "-late") == 0;
    if (stays || (argc > 1 && std::strcmp(argv[argc - 1], "-learn") == 0)) {
        rv::palette::SetTestDelay(40);
        s.late = true;
        for (int i = 0; i < (stays ? 20 : 6); ++i) {
            s.locked = i % 2 != 0;
            s.swing = i % 6 == 4;
            s.Run(3, i % 3 ? 41.0f : 0.1f, i % 3 ? 90.0f : 0.0f);
        }
        s.locked = s.swing = false;
        rv::palette::SetTestDelay(0);
        s.late = false;
        for (int i = 0; i < 6 && !s.written; ++i) {
            s.Run(1, 0.1f, 0);
            s.Run(4, 35, i % 2 ? -90.0f : 60.0f);
        }
        s.Run(3, 41, -90);
        std::printf("      written into the palettes at %.1f s\n", s.writtenAt);
        SayTally("learned with the threads late", s.tally);
        if (!s.firstWrong.empty()) std::printf("      the first wrong one: %s\n      %s\n", s.firstWrong.c_str(), s.wrongEntries.c_str());
        for (const auto& [name, n] : s.left) std::printf("      left to the game beside the player's: %s, %d draws\n", name.c_str(), n);
        std::fflush(stdout);
        ExitProcess(s.tally.wrong ? 1 : 0);
    }
    // As run62: a few seconds standing, a dash, a stop, then fighting at 20 to 45 m/s with sharp turns, then boosts.
    s.Run(2.5, 0, 0);
    s.Run(1, 38, 0);
    s.Run(1, 0.1f, 0);
    s.Run(3, 35, 60);
    s.Run(1, 2, 20);
    const Tally learned = s.tally;
    SayTally("the first seconds", learned);
    Check(s.writtenAt > 0 && s.writtenAt < 9, "the arms are written into the palettes within nine seconds of play");
    std::printf("      ... after %.1f s\n", s.writtenAt);
    Check(learned.mixed == 0 && learned.wrong == 0 && learned.game == 0, "... and until then the VRIK body's own write into the pose has them: never the game's, never some of each");
    Check(learned.changes <= 1, "... changed over once");
    if (argc > 1 && std::strcmp(argv[1], "-first") == 0) {  // only these seconds, to have them many times
        std::printf("palette_sortie_selftest: the first seconds: the frame before's bones, %d draws kept, %d wrong; %d built again, %d wrong%s\n", s.pastSeen[1], s.pastWrong[1],
                    s.pastSeen[0], s.pastWrong[0], s.pasts.c_str());
        std::fflush(stdout);
        ExitProcess(s.pastWrong[0] + s.pastWrong[1] ? 1 : 0);
    }
    s.oddEvery = 1, s.culls = false;  // from here on the VRIK body's write is there in no frame: the palettes alone
    s.enemyAway = 25;
    s.Run(4, 41, 170);
    s.Run(3, 44, -250);
    s.enemyAway = 9;
    s.Run(1, 0.3f, 0);
    s.Run(3, 114, 60);
    s.Run(4, 229, 70);
    s.Run(1, 0, 0);
    const Tally fight = s.Since(learned);
    SayTally("the fight, 0 to 229 m/s", fight);
    if (!s.firstWrong.empty()) std::printf("      the first wrong one: %s\n", s.firstWrong.c_str());
    Check(fight.ours == fight.frames, "0 to 229 m/s, turning at up to 250 deg/s: the arms, the chest and the guns the player's in EVERY frame and pass");

    // Shots, a third of a second apart: standing, walking, in a sudden turn, in an assault boost, and with the sword between them.
    const Tally peace = s.tally;
    s.firstWrong.clear();
    s.fire = true;
    s.Run(2, 0.1f, 0);
    s.oddEvery = 3, s.culls = true;  // ... in two of three
    s.Run(2, 41, 60);
    s.Run(1, 20, 600);
    s.Run(1, 20, -600);
    s.Run(2, 320, 20);
    s.fire = false, s.swing = true;
    s.Run(1, 60, 90);
    s.fire = true, s.swing = false;
    s.Run(1, 320, -40);
    s.Run(1, 41, 60);
    s.oddEvery = 16;  // as in run71
    s.Run(1, 41, -60);
    s.fire = false;
    const Tally shots = s.Since(peace);
    SayTally("shots, standing to 320 m/s", shots);
    if (!s.firstWrong.empty()) std::printf("      the first wrong one: %s\n", s.firstWrong.c_str());
    Check(shots.ours == shots.frames, "shots with recoil through the collar and the arm, walking, turning at 600 deg/s, boosting at 320 m/s: the player's in EVERY frame");
    Check(Logged("forgotten, and learned again") == 0, "... and no palette was forgotten for it");

    // The blade not drawn, and one of another mech's in its place.
    const Tally all = s.tally;
    s.leftOut = "blade";
    s.Run(1.5, 41, 60);
    s.leftOut = nullptr;
    s.Run(0.5, 41, 60);
    const Tally fewer = s.Since(all);
    SayTally("the blade not drawn, another mech's is", fewer);
    Check(fewer.ours == fewer.frames, "the blade left out of the picture for a while: the player's in every frame");

    const Tally before = s.tally;
    s.between = true;
    s.Run(2, 41, 120);
    s.Run(2, 200, 40);
    s.between = false;
    const Tally half = s.Since(before);
    SayTally("drawn half way between two poses", half);
    if (!s.firstWrong.empty()) std::printf("      the first wrong one: %s\n", s.firstWrong.c_str());
    Check(half.ours == half.frames, "frames drawn between two poses and places: the player's in every one");

    const Tally seen = s.tally;
    for (int i = 0; i < 400; ++i) {
        s.speed = 120;
        s.turn = 90;
        s.blind = i % 8 >= 5;
        s.Frame();
    }
    s.blind = false;
    const Tally unseen = s.Since(seen);
    SayTally("three poses in eight never seen whole", unseen);
    Check(unseen.ours == unseen.frames, "poses never seen whole, at 120 m/s: the player's in every frame");

    // Locked on, in a fight.
    const Tally free_ = s.tally;
    s.firstWrong.clear();
    s.locked = true;
    s.enemyAway = 12;
    s.Run(2, 0.1f, 0);
    s.Run(3, 60, 150);
    s.enemyAway = 9;
    s.Run(2, 200, 60);
    const Tally locked = s.Since(free_);
    SayTally("locked on", locked);
    if (!s.firstWrong.empty()) std::printf("      the first wrong one: %s\n", s.firstWrong.c_str());
    Check(locked.ours == locked.frames, "locked on, the game's arms written 2 to 4 times a frame, 60 to 90 deg from each other: the player's in every frame");

    // A sword attack: the game's arm swings far from ours, four poses a frame.
    const Tally calm = s.tally;
    s.firstWrong.clear();
    s.locked = false;
    s.swing = true;
    s.Run(2, 20, 60);
    s.Run(1, 150, 30);
    s.Run(1, 0.1f, 0);
    s.swing = false;
    s.locked = true;
    const Tally sword = s.Since(calm);
    SayTally("a sword attack", sword);
    if (!s.firstWrong.empty()) std::printf("      the first wrong one: %s\n", s.firstWrong.c_str());
    Check(sword.ours == sword.frames, "a sword attack, the game's arm through 260 deg twice a second: the player's in every frame");

    // The game begins to draw a frame behind its camera writes, and stops again, four times a second at boost speed.
    const Tally lag = s.tally;
    s.firstWrong.clear();
    s.locked = false;
    for (int k = 0; k < 8; ++k) {
        s.behind = k % 2 == 0;
        s.Run(0.25, k < 4 ? 229.0f : 60.0f, k < 4 ? 40.0f : -150.0f);
    }
    s.behind = false;
    s.locked = true;
    const Tally lagged = s.Since(lag);
    SayTally("drawn a frame behind, on and off", lagged);
    if (!s.firstWrong.empty()) std::printf("      the first wrong one: %s\n", s.firstWrong.c_str());
    Check(lagged.wrong == 0 && lagged.mixed == 0, "drawn a frame behind its camera writes, on and off at 229 m/s: never a wrong place, never some of each");
    Check(lagged.ours == lagged.frames, "... and the player's in every frame, also where it changes");

    // The chest and all it carries the other way round than the legs, there and back at once: the stick pulled back.
    const Tally facing = s.tally;
    s.firstWrong.clear();
    for (int k = 0; k < 3; ++k) {
        s.locked = k == 2;
        s.twist = 180;
        s.Run(1, 40, 30);
        s.twist = k == 1 ? 90.0f : 0.0f;
        s.Run(1, 90, -60);
    }
    s.twist = -1;
    s.locked = true;
    const Tally round = s.Since(facing);
    SayTally("the chest 180 deg from the legs", round);
    if (!s.firstWrong.empty()) std::printf("      the first wrong one: %s\n", s.firstWrong.c_str());
    Check(round.ours == round.frames, "the chest up to 180 deg from the legs, there and back in a third of a second: the player's in every frame");

    // The module's own threads 5 to 40 ms late at every step.
    const Tally quick = s.tally;
    s.firstWrong.clear();
    rv::palette::SetTestDelay(40);
    s.late = true;
    s.Run(3, 60, 150);
    s.locked = false;
    s.Run(2, 0.1f, 0);
    s.Run(3, 229, 70);
    s.swing = true;
    s.Run(2, 44, -250);
    s.swing = false;
    const Tally late = s.Since(quick);
    SayTally("the module's threads 5 to 40 ms late", late);
    if (!s.firstWrong.empty()) std::printf("      the first wrong one: %s\n", s.firstWrong.c_str());
    Check(late.wrong == 0 && late.mixed == 0, "the module's threads 5 to 40 ms late: never a wrong bone, never some of the player's and some of the game's");
    Check(late.ours == late.frames, "... and the player's in every frame");

    // ... and drawn a frame behind the camera meanwhile, on and off (int-all on a busy PC: the hands' answer of another frame).
    const Tally busy = s.tally;
    s.firstWrong.clear();
    for (int k = 0; k < 6; ++k) {
        s.behind = k % 2 == 0;
        s.Run(k % 2 ? 0.5 : 1.0, k < 3 ? 229.0f : 60.0f, k < 3 ? 40.0f : -150.0f);
    }
    s.behind = false;
    const Tally both = s.Since(busy);
    SayTally("a frame behind on and off, the threads late", both);
    if (!s.firstWrong.empty()) std::printf("      the first wrong one: %s\n", s.firstWrong.c_str());
    Check(both.wrong == 0 && both.mixed == 0, "drawn a frame behind with the threads late: never a wrong bone, never some of each");
    Check(both.ours == both.frames, "... and the player's in every frame, also where it changes");

    Check(s.tally.posed == learned.posed, "from the first palette on every frame is the palettes' to answer for");
    std::printf("      the frame before's bones, where that frame had them: %d draws, %d wrong; built again: %d, %d wrong%s%s\n", s.pastSeen[1], s.pastWrong[1], s.pastSeen[0],
                s.pastWrong[0], s.pasts.empty() ? "" : "; the first ones:", s.pasts.c_str());
    Check(s.pastSeen[0] > 500 && s.pastSeen[1] > 500 && !s.pastWrong[0] && !s.pastWrong[1], "the bones of the frame before, for the motion: as that frame drew them");
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(2300));
        const std::string line = LastLogged("palette: HELD:");
        unsigned long long a[4] = {};
        const size_t left = line.find("the left arm"), right = line.find("the right arm");
        auto since = [&](size_t from, unsigned long long* two) {
            const size_t at = from == std::string::npos ? from : line.find("since the start ", from);
            return at != std::string::npos && std::sscanf(line.c_str() + at, "since the start %llu, %llu", two, two + 1) == 2;
        };
        const bool read = since(left, a) && since(right, a + 2);
        std::printf("      %s\n      drawn here without the gun and the blade: %d frames; the blade another mech's: %d\n", line.c_str(), s.absent[0], s.theirs);
        // (With the player's gun out of the picture another mech's of the same kind may stand where it would be: a few frames.)
        Check(read && std::llabs(static_cast<long long>(a[0] + a[1]) - s.absent[0] - s.theirs) <= 3 && std::llabs(static_cast<long long>(a[2] + a[3]) - s.absent[1]) <= 3 &&
                  a[1] <= 6 && a[3] <= 6,
              "the log says for each arm in how many frames what it holds was not drawn, and that it was the player's in all the others");
    }
    s.last = 0;

    // Everything learned again like that, half of the time locked on: another AC.
    const Tally known = s.tally;
    s.firstWrong.clear();
    s.writtenAt = -1;
    const double from = s.clock;
    // It comes in the middle of a frame that has the player's arms in its first list: the rest of it would be the game's.
    s.midFrame = [] {
        {
            std::lock_guard lock(g_layoutMutex);
            g_layout.skeleton.address += 0x100;
        }
        ++g_layoutGen;
    };
    for (int i = 0; i < 6; ++i) {
        s.locked = i % 2 != 0;
        s.swing = i == 4;
        s.Run(3, i % 3 ? 41.0f : 0.1f, i % 3 ? 90.0f : 0.0f);
    }
    s.locked = false;
    const Tally again = s.Since(known);
    SayTally("learned again with the threads late", again);
    if (!s.firstWrong.empty()) std::printf("      the first wrong one: %s\n", s.firstWrong.c_str());
    std::printf("      written into the palettes %.1f s after the new AC\n", s.writtenAt < 0 ? -1.0 : s.writtenAt - from);
    Check(again.game == 0, "... and the VRIK body's own write has the arms meanwhile, from the first frame on");
    Check(again.wrong == 0 && again.mixed == 0, "a new AC learned with the threads late and a lock on: never a wrong bone, never a mix");
    rv::palette::SetTestDelay(0);
    s.late = s.swing = false;
    const Tally tired = s.tally;
    for (int i = 0; i < 6 && !s.written; ++i) {  // (as one plays: a stop now and then)
        s.Run(1, 0.1f, 0);
        s.Run(4, 35, i % 2 ? -90.0f : 60.0f);
    }
    const bool back = s.written;
    s.Run(3, 41, -90);
    const Tally rested = s.Since(tired);
    SayTally("the new AC, the threads in time again", rested);
    if (!s.firstWrong.empty()) std::printf("      the first wrong one: %s\n", s.firstWrong.c_str());
    Check(rested.game == 0 && rested.mixed == 0 && rested.wrong == 0, "the new AC, the threads in time again: never the game's, never some of each");
    std::printf("      written into the palettes %.1f s after the new AC\n", s.writtenAt < 0 ? -1.0 : s.writtenAt - from);
    Check(back, "... and written into its palettes within half a minute");

    std::printf("      flashes in all of it (the player's, the game's for ten frames at most, the player's): %d in %d frames\n", s.tally.flashes, s.tally.frames);
    Check(s.tally.flashes == 0, "no flash of the game's arms between the player's");
    {
        // The module's own count, as the log has it, against what was drawn here: the next run in the headset is judged by it.
        std::this_thread::sleep_for(std::chrono::milliseconds(2300));
        const std::string line = LastLogged("palette: FRAMES:");
        unsigned long long player = 0, game = 0, mixed = 0, none = 0, flashes = 0;
        const size_t from = line.find("since the start: ");
        const bool read = from != std::string::npos &&
                          std::sscanf(line.c_str() + from, "since the start: %llu, %llu, %llu, %llu; flashes %llu", &player, &game, &mixed, &none, &flashes) == 5;
        std::printf("      %s\n", line.c_str());
        std::printf("      counted here: %d frames, %d of them before the palettes were known, %d the game's, %d of both, %d flashes\n", s.tally.frames, s.tally.posed, s.tally.game,
                    s.tally.mixed, s.tally.flashes);
        // (Written from up to an odd frame, one in sixteen, before it can be told here.)
        const long long until = s.tally.frames - s.tally.posed;
        Check(read && static_cast<long long>(player) >= until - 3 && static_cast<long long>(player) <= until + 40 && mixed == static_cast<unsigned long long>(s.tally.mixed) &&
                  flashes == static_cast<unsigned long long>(s.tally.flashes),
              "the log's count of the frames and the flashes is the one that was drawn");
    }
    Check(!s.everHeld, "the VRIK body's own write into the pose was never held back");
    std::printf("      the weapons' own places: %d the player's, %d the game's, %d neither\n", s.objectsOurs, s.objectsLeft, s.objectsWrong);
    Check(s.objectsWrong == 0, "the one matrix that says where a weapon stands: the player's or the game's, never a third place");
    std::printf("      the head the game's under the player's arms, before its palette was known: %d frames\n", s.headAlone);
    Check(s.headEver, "the head joins them");
    std::string leftIn;
    for (const auto& [name, n] : s.left) leftIn += name + " " + std::to_string(n) + ", ";
    if (!leftIn.empty()) std::printf("      left to the game beside the player's: %sdraws\n", leftIn.c_str());
    if (!s.firstTouched.empty()) std::printf("      the other mech's arms were written %d times, first in %s\n", s.enemyTouched, s.firstTouched.c_str());
    Check(s.enemyTouched == 0, "another mech with the same arms, down to 9 m away: untouched");
    if (!s.firstOther.empty()) std::printf("      the legs were written %d times, first in %s\n", s.othersTouched, s.firstOther.c_str());
    Check(s.othersTouched == 0, "the legs: untouched");
    Check(Logged("STOPPED") == 0, "... and never about to be written");
    Check(Logged("a draw of 3 vertices") == 0, "no full-screen triangle is said to use the AC's bones");
    std::printf("      %s\n", LastLogged("palette: ARMS:").c_str());
    std::printf("      %s\n", LastLogged("palette: learn:").c_str());
    std::printf("      %s\n", LastLogged("ms this second on the submitting threads").c_str());

    if (g_failures && !g_verbose) {
        std::lock_guard lock(g_logMutex);
        for (const std::string& l : g_logLines)
            if (l.find("FOUND") != std::string::npos || l.find("write:") != std::string::npos || l.find("KEPT ON") != std::string::npos) std::printf("    | %.260s\n", l.c_str());
    }
    DeleteFileW(g_file.c_str());
    std::printf("palette_sortie_selftest: %d failure(s)\n", g_failures);
    std::fflush(stdout);
    ExitProcess(g_failures == 0 ? 0 : 1);  // the module's threads never end
}
