#pragma once
// The director (docs/DIRECTOR.md): one place that says which situation the game is in, and hands the view over and
// back. Play is seen from the AC's head in native stereo; everything else stays the game's own, on the theater screen.
//
//   Signs      what was seen this moment (Director.cpp reads them; a sign that could not be read says Unknown)
//   Director   the signs over time, as one State
//   kTable     what each State means for each part of the mod: the one table
//
// Three rules hold it together:
// - Back to play is never earned by the player. As soon as the game draws from its chase camera again, the view goes
//   back to the AC's head by itself (`backMs`), after a scene, a retry or an area change alike.
// - One odd look never throws the player out (`cutMs`), and a camera the game moves never keeps them in for longer.
// - No sign is trusted for ever. The chase camera's word counts once it was seen to be right, and loses its vote when
//   it flaps. While it is drawn in play, the game's own word for a scene, a movie or a load waits; and one that holds the
//   view back although it is drawn again is overruled (`doubtMs`).
// - Another camera alone is no scene as long as the game says there is none (both words proven live, run68): a wrong
//   SCENE in play is worse than a late one. Without the game's word it is.
// - A stop is held, whatever stopped it: the pair stays, nothing is thrown away. Only a word, a load or an end moves on.
//
// Pure: director_selftest plays every state after every other, with signs missing, late and wrong.
#include <cstddef>
#include <cstdint>

namespace rv::director {

enum class State : uint8_t { Loading, Briefing, Play, Menu, Scene, Movie, Dead, Leaving, kCount };
inline constexpr int kStates = static_cast<int>(State::kCount);

inline const char* StateName(State s) {
    switch (s) {
        case State::Loading: return "LOADING";
        case State::Briefing: return "BRIEFING";
        case State::Play: return "PLAY";
        case State::Menu: return "MENU";
        case State::Scene: return "SCENE";
        case State::Movie: return "MOVIE";
        case State::Dead: return "DEAD";
        case State::Leaving: return "LEAVING";
        case State::kCount: break;
    }
    return "?";
}

// Stereo: the eyes' pair (Off: the theater screen). Camera: the head at the AC's eyes. HudPanel: the HUD on its own
// panel; it follows the pair by itself (ui/UiPass.h SplitWanted).
enum class Part : uint8_t { Stereo, Camera, HudPanel, Arms, Aim, Reload, Holsters, Sword, Turning, kCount };
inline constexpr int kParts = static_cast<int>(Part::kCount);

inline const char* PartName(Part p) {
    switch (p) {
        case Part::Stereo: return "stereo";
        case Part::Camera: return "head camera";
        case Part::HudPanel: return "HUD panel";
        case Part::Arms: return "arms";
        case Part::Aim: return "aim";
        case Part::Reload: return "reloads";
        case Part::Holsters: return "holsters";
        case Part::Sword: return "sword";
        case Part::Turning: return "turning";
        case Part::kCount: break;
    }
    return "?";
}

// Off: writes nothing and forgets. Held: writes nothing new and stays as it is. On: at work.
enum class Use : uint8_t { Off, Held, On };

struct Row {
    State state;
    Use use[kParts];
};

// The table. What a state means for each part; nothing else decides it. (Dead: the head stays on the wreck for
// `wreckMs`, then the theater screen: Director::UseOf.)
inline constexpr Use kOff = Use::Off, kHeld = Use::Held, kOn = Use::On;
inline constexpr Row kTable[kStates] = {
    //                  stereo camera  HUD   arms    aim  reload holsters sword turning
    {State::Loading,  {kOff,  kOff,  kOff,  kOff,  kOff, kOff,  kHeld,  kOff,  kOff}},
    {State::Briefing, {kOff,  kOff,  kOff,  kOff,  kOff, kOff,  kOff,   kOff,  kOff}},
    {State::Play,     {kOn,   kOn,   kOn,   kOn,   kOn,  kOn,   kOn,    kOn,   kOn}},
    {State::Menu,     {kHeld, kHeld, kHeld, kHeld, kHeld, kHeld, kHeld, kHeld, kHeld}},
    {State::Scene,    {kOff,  kOff,  kOff,  kOff,  kOff, kOff,  kHeld,  kOff,  kOff}},
    {State::Movie,    {kOff,  kOff,  kOff,  kOff,  kOff, kOff,  kHeld,  kOff,  kOff}},
    {State::Dead,     {kOn,   kOn,   kOn,   kOff,  kOff, kOff,  kOff,   kOff,  kOff}},
    {State::Leaving,  {kOff,  kOff,  kOff,  kOff,  kOff, kOff,  kOff,   kOff,  kOff}},
};
inline constexpr Use InTable(State s, Part p) { return kTable[static_cast<int>(s)].use[static_cast<int>(p)]; }

enum class Tri : uint8_t { Unknown, No, Yes };
inline Tri Of(bool yes) { return yes ? Tri::Yes : Tri::No; }
inline const char* TriName(Tri t) { return t == Tri::Yes ? "yes" : t == Tri::No ? "no" : "?"; }

// What was seen, all of it read the same moment. The times are "how long ago".
struct Signs {
    uint64_t nowMs = 0;
    bool leaving = false;     // the game is closing (common/Exiting.h)
    bool player = false;      // the player's AC, and its place, were read
    uint64_t playerId = 0;    // which object it is: another one is another sortie
    bool placed = false;      // the AC stands somewhere: a sortie being loaded has it at 0, 0, 0 [live, runs 61-65]
    bool moved = false;       // it moved 3 m by itself (the old rule; only used without the chase camera's word)
    uint32_t frameMs = 0;     // since the game's last frame
    uint32_t cameraMs = 0;    // since the game last wrote its chase camera (CameraWord.h SilentMs: 0 where it cannot be seen)
    uint32_t drawnMs = 0;     // since the drawn camera was last a new value: `chase` is as old as that
    bool still = false;       // its frames have no scene in them (nstereo/CamGuard.h StillScene)
    bool menuPressed = false; // the Menu button went down in the last second and a half
    bool away = false;        // the game's camera is over 100 m from the AC
    Tri garage = Tri::Unknown;  // the garage's lens, or the chase camera's Garage mode
    Tri chase = Tri::Unknown;   // the camera the game wrote is its chase camera's
    Tri dead = Tri::Unknown;    // no AP left, or dying; Unknown until this AC was seen alive
    Tri scene = Tri::Unknown, movie = Tri::Unknown, load = Tri::Unknown;  // the game's own word for them
};

struct Times {
    uint32_t cutMs = 60;        // play's signs gone this long: the view is let go (4 frames at 60 a second)
    uint32_t backMs = 150;      // play's signs back this long: the view is taken
    uint32_t backOldMs = 1000;  // ... without the chase camera's word: the game says the scene is over, or the AC moved 3 m
    uint32_t backOddMs = 8000;  // ... against its word, while it never was right yet
    uint32_t awayMs = 500;      // the camera over 100 m away in play though the game says no scene: this long
    uint32_t quietMs = 150;     // frames without the chase camera written for this long: the game stands still
    uint32_t wreckMs = 1500;    // the head stays on the wreck
    uint32_t doubtMs = 2000;    // a scene, movie or load sign against the drawn camera: overruled
    uint32_t stallMs = 100;     // no frame for this long: nothing new is known, nothing changes
    uint32_t flapMs = 20000;    // three short "scenes" (each under kShortMs) by the chase camera's word alone within this
    static constexpr uint32_t kShortMs = 2000;
    static constexpr uint32_t kStepMs = 20;  // one Step counts for at most this: a gap in our looks proves nothing
    static constexpr uint32_t kProvenMs = 200;
    static constexpr uint32_t kOddMs = 20;
    static constexpr uint32_t kFreshMs = 200;    // an older camera says nothing against a word: a movie over a world that stands still
    static constexpr uint32_t kStuckMs = 10000;  // overruled and still at it this much later: a strike against it
};

struct Answer {
    State state = State::Loading, was = State::Loading;
    bool changed = false;
    const char* why = "";      // of the change (of the state, between changes)
    uint64_t lastedMs = 0;     // how long the state before lasted
    Use use[kParts] = {};
    bool handedBack = false;   // the camera went from Off to the AC's eyes in this step
    bool letGo = false;        // ... or the other way
    const char* note = nullptr;  // a sign lost its vote in this step
    bool Is(Part p, Use u) const { return use[static_cast<int>(p)] == u; }
    bool Uses(Part p) const { return use[static_cast<int>(p)] != Use::Off; }
};

class Director {
public:
    Times t;

    Answer Step(const Signs& s) {
        if (!lastMs_) since_ = s.nowMs;
        const uint64_t dt = !lastMs_ || s.nowMs <= lastMs_ ? 0 : s.nowMs - lastMs_ < Times::kStepMs ? s.nowMs - lastMs_ : Times::kStepMs;
        lastMs_ = s.nowMs;
        clock_ += dt;
        note_ = nullptr;
        if (s.playerId && s.playerId != player_) {
            player_ = s.playerId;
            chaseOff_ = false;
            shorts_ = 0;
            for (Doubt& d : doubt_) d.strikes = 0;
        }
        const bool quiet = s.frameMs <= t.stallMs && (s.still || s.cameraMs > t.quietMs);
        if (!quiet) quiet_ = false;
        else if (!quiet_) {
            quiet_ = true;
            quietAt_ = clock_;
            byButton_ = s.menuPressed;
        } else if (s.menuPressed && clock_ - quietAt_ < 200) {
            byButton_ = true;  // its press was seen a moment later than what it did
        }
        const bool plain = s.player && s.placed && s.garage != Tri::Yes && !quiet && s.frameMs <= t.stallMs && !s.away;
        if (plain && s.chase == Tri::Yes && !proven_ && (provenFor_ += dt) >= Times::kProvenMs) proven_ = true;
        const bool chaseSays = plain && proven_ && !chaseOff_ && s.chase == Tri::Yes && s.drawnMs <= Times::kFreshMs;
        // The chase camera drawn in play: no other word throws the player out of it (a scene's comes with its fade-out,
        // and the game may call something a scene that leaves the camera and the AC alone). It counts once that camera has
        // been gone for `cutMs`: one odd look with a word left over from the last scene is not a scene.
        if (chaseSays) chaseAt_ = clock_;
        const bool inPlay = state_ == State::Play && chaseAt_ && clock_ - chaseAt_ < t.cutMs;
        const bool scene = Believed(0, s.scene, inPlay, chaseSays, dt, "the scene sign is overruled: the chase camera is drawn");
        const bool movie = Believed(1, s.movie, inPlay, chaseSays, dt, "the movie sign is overruled: the chase camera is drawn");
        const bool load = Believed(2, s.load, inPlay, chaseSays, dt, "the load sign is overruled: the chase camera is drawn");

        const Want w = Look(s, quiet, scene, movie, load);
        if (w.state == State::Play) {
            if (!playing_) playAt_ = clock_;
            playing_ = true;
            seenPlayAt_ = clock_;
        } else if (w.sure || clock_ - seenPlayAt_ > Times::kOddMs) {
            playing_ = false;  // one odd look on the way back does not start it over
        }
        Answer a;
        a.was = state_;
        if (w.state != state_ && Ready(w)) {
            a.lastedMs = s.nowMs - since_;
            Judge(w, s.nowMs);
            state_ = w.state;
            why_ = w.why;
            sinceClock_ = clock_;
            since_ = s.nowMs;
            wreckOver_ = !camera_;  // the head stays on the wreck; it never goes to one
            byChase_ = w.chase;
            a.changed = true;
        }
        if (w.state != state_) {
            if (w.state != next_) nextAt_ = clock_;
            next_ = w.state;
        } else {
            next_ = state_;
        }
        if (state_ == State::Dead && !wreckOver_)
            wreckOver_ = clock_ - sinceClock_ >= t.wreckMs || (s.chase == Tri::No && proven_ && clock_ - sinceClock_ >= t.cutMs) || quiet;
        a.state = state_;
        a.why = why_;
        a.note = note_;
        for (int i = 0; i < kParts; ++i) a.use[i] = UseOf(static_cast<Part>(i));
        const bool camera = a.Uses(Part::Camera);
        a.handedBack = camera && !camera_;
        a.letGo = !camera && camera_;
        camera_ = camera;
        return a;
    }

    State Now() const { return state_; }
    bool ChaseTrusted() const { return proven_ && !chaseOff_; }

private:
    struct Want {
        State state;
        const char* why;
        bool sure = false;   // no doubt about it: at once
        bool chase = false;  // the chase camera's word alone
        uint32_t back = 0;   // into Play: how long its signs must have stood
        uint32_t cut = 0;    // out of Play: not before this, if longer than `cutMs`
    };

    // The table, but for the wreck.
    Use UseOf(Part p) const {
        if (state_ == State::Dead && wreckOver_) return Use::Off;
        return InTable(state_, p);
    }

    // What this moment looks like, taken alone.
    Want Look(const Signs& s, bool quiet, bool scene, bool movie, bool load) const {
        if (s.leaving) return {State::Leaving, "the game is closing", true};
        if (!s.player) return {State::Loading, "no AC of the player's", true};
        if (load) return {State::Loading, "the game says it loads", true};
        if (movie) return {State::Movie, "the game says it plays a movie", true};
        if (scene) return {State::Scene, "the game says it plays a scene", true};
        if (s.frameMs > t.stallMs) return {state_, why_};
        if (s.garage == Tri::Yes) return {State::Briefing, "the garage's camera"};
        if (!s.placed) return {State::Loading, "the AC is not in its place yet"};
        if (s.dead == Tri::Yes) return {State::Dead, "the AC is down", true};
        const bool before = state_ == State::Loading || state_ == State::Briefing || state_ == State::Leaving;
        if (quiet) {
            if (before) return {State::Loading, "no camera, no scene drawn"};
            if (state_ == State::Play || state_ == State::Menu)
                return {State::Menu, byButton_ ? "the pause menu" : "the game stands still, and nobody pressed Menu"};
            return {state_, why_};
        }
        const bool none = s.scene == Tri::No && s.movie != Tri::Yes;  // the game's own word, not only the lack of one
        const bool ours = state_ == State::Play || state_ == State::Menu;
        if (s.away) return {before ? State::Loading : State::Scene, "the camera is over 100 m from the AC", false, false, 0, ours && none ? t.awayMs : 0};
        // Only its own word counts, and only once it was right.
        const Tri chase = chaseOff_ ? Tri::Unknown : s.chase;
        if (chase == Tri::Yes) return {State::Play, "the chase camera is drawn", false, false, t.backMs};
        if (none) {
            if (ours) return {State::Play, "another camera, but the game says there is no scene", false, false, 0};
            if (!before || s.moved) return {State::Play, "the game says there is no scene", false, false, t.backOldMs};
        }
        if (chase == Tri::No && proven_) return {before ? State::Loading : State::Scene, "the game moves the camera itself", false, true};
        if (state_ == State::Play || state_ == State::Menu) return {State::Play, "no word from the chase camera", false, false, 0};
        if (s.moved) return {State::Play, "the AC moved and the camera is near (the old rule)", false, false, chase == Tri::No ? t.backOddMs : t.backOldMs};
        return {before ? State::Loading : state_, "no word from the chase camera, and the AC has not moved"};
    }

    bool Ready(const Want& w) const {
        if (w.sure) return true;
        if (w.state == State::Play) {
            if (state_ == State::Menu) return true;  // nothing was let go: the game goes on, and so do we
            return clock_ - playAt_ >= w.back;
        }
        const uint32_t cut = w.cut > t.cutMs ? w.cut : t.cutMs;
        if (state_ == State::Play) return clock_ - seenPlayAt_ >= cut;
        return next_ == w.state && clock_ - nextAt_ >= cut;
    }

    // Does this change show that a sign is not to be trusted? A scene only the chase camera's word made, over within
    // two seconds, three times in `flapMs`: the view would go to and fro in the player's face.
    void Judge(const Want& w, uint64_t nowMs) {
        if (state_ != State::Scene || w.state != State::Play || !byChase_ || nowMs - since_ >= Times::kShortMs) return;
        if (!shorts_ || nowMs - firstShort_ > t.flapMs) {
            shorts_ = 0;
            firstShort_ = nowMs;
        }
        if (++shorts_ < 3) return;
        chaseOff_ = true;
        note_ = "the chase camera's word flaps: it has no vote for the rest of this sortie";
    }

    bool Believed(int i, Tri sign, bool inPlay, bool chaseSays, uint64_t dt, const char* text) {
        Doubt& d = doubt_[i];
        if (sign != Tri::Yes) {
            d = {0, 0, false, d.strikes};
            return false;
        }
        if (d.over && d.overFor < Times::kStuckMs && (d.overFor += dt) >= Times::kStuckMs) ++d.strikes;
        if (inPlay || d.over || d.strikes >= 3) return false;
        d.against = chaseSays ? d.against + dt : 0;
        if (d.against < t.doubtMs) return true;
        d.over = true;
        note_ = text;
        return false;
    }

    struct Doubt {
        uint64_t against = 0, overFor = 0;
        bool over = false;
        int strikes = 0;
    };

    State state_ = State::Loading, next_ = State::Loading;
    const char* why_ = "the start";
    uint64_t clock_ = 1000, lastMs_ = 0;  // the time looked at, in steps of kStepMs at most
    uint64_t since_ = 0, sinceClock_ = 0, nextAt_ = 0;
    uint64_t playAt_ = 0, seenPlayAt_ = 0, quietAt_ = 0, chaseAt_ = 0;
    bool playing_ = false, quiet_ = false, byButton_ = false, wreckOver_ = false, byChase_ = false, camera_ = false;
    uint64_t player_ = 0, firstShort_ = 0, provenFor_ = 0;
    bool proven_ = false, chaseOff_ = false;
    int shorts_ = 0;
    Doubt doubt_[3];
    const char* note_ = nullptr;
};

}  // namespace rv::director
