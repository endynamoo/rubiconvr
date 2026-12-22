#pragma once
// The mod's sounds in the headset: ONE stream on Windows' default output and one thread of ours, shared by every part
// that sounds (reload/ReloadSound, carry/CarrySound, blade/BladeSound). Each part is a Source: it reads its own
// switch file, makes its sounds, decides what plays, and adds its samples. The thread sums them, limits (sound/Mixer.h
// Limiter: never over -3 dBFS) and gives them to WASAPI in shared mode, 20 ms ahead. It also gives the hands their
// vibrations (sound/Hands.h), with or without an output.
//
// Our stream is in the game's process and its session: muted in Windows' volume mixer, ours is silent too, and the
// log says so, once each time it changes. Nothing here changes the mixer. No output, or one that goes away: quiet, one
// line, tried again every few seconds. Without any part's file: no output, a look for the files once a second.
#include <cstddef>
#include <cstdint>
#include <string>

#include "sound/Hands.h"
#include "sound/Place.h"

namespace rv::sound {

// One turn of the player's thread (every 10 ms or so while something is on).
struct Turn {
    uint64_t now = 0;      // GetTickCount64
    float dt = 0;          // seconds since the last
    bool playing = true;   // the AC is in play: no menu, no pause, no scene
    bool output = false;   // there is an output to be heard on
    const Where* where = nullptr;
    const Shoulders* shoulders = nullptr;
    Hands* hands = nullptr;
};

// All of it on the player's thread.
class Source {
public:
    // Its settings file, once a second (it may touch the disk).
    virtual void Settings() = 0;
    // It wants its turns; and an output to be heard on.
    virtual bool On() const = 0;
    virtual bool Audible() const = 0;
    // Makes one more of its sounds; false: they are all there. Called at the lowest priority, never while it plays.
    virtual bool MakeOne() = 0;
    // Its settings ask for sounds it has not made: MakeOne is called again, and it has no turns until they are there.
    virtual bool Lacks() const { return false; }
    // What happened since the last turn. True: it has something to play.
    virtual bool Step(const Turn& t) = 0;
    virtual void Render(float* add, int frames) = 0;
    // The output is gone, or the part is off.
    virtual void Silence() = 0;
    // How long the thread may sleep while nothing plays.
    virtual uint32_t RestMs() const { return 250; }

protected:
    ~Source() = default;  // they are statics: never destroyed
};

// Before or after Start, from any thread; `s` lives for ever.
void Add(Source* s);
// The player's thread; the first call only.
void Start();
// A source has something new: the thread takes its turn now.
void Kick();

// Where the head and hands are, whether the AC is in play, and the vibrations' way out (a hand, 0..1, ms, hertz).
// Without them: a sound is at its hand's side, always in play, and nothing is felt.
void ConnectWhere(bool (*read)(Where*));
void ConnectPlaying(bool (*playing)());
void ConnectVibration(void (*give)(int hand, float strength, float ms, float hz));
// The real ones (sound/Headset.cpp).
void ConnectHeadset();

// Any thread: another part vibrates this hand for so long (the blade's hum waits).
void HoldHand(int hand, uint32_t ms);

// A settings file next to the game's exe. False: it is not there.
bool ReadSettings(const wchar_t* name, std::string* out);

// For a self-test's --open-output: the output opened, one buffer of silence written and closed, never started.
// What happened into `text`; false when it could not be opened.
bool TryOutput(char* text, size_t size);

}  // namespace rv::sound
