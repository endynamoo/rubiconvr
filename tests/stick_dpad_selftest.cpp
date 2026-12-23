// The right stick's up and down in play as the game's D-pad (src/input/StickDpad.h): a push gives one press, and nothing else ever does: turns
// at every speed, a sloppy diagonal, a thumb that shakes, rolls or clicks, a push across a menu. Run: build\bin\stick_dpad_selftest.exe
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <random>
#include <string>

#include "input/StickDpad.h"

using namespace rv::padmap;
using Why = StickDpad::Why;

namespace {
int g_failures = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

constexpr double kRates[] = {60, 72, 90, 120};
constexpr double kRad = 0.0174533;

struct Thumb {
    double x = 0, y = 0;
    bool click = false, play = true;
};
// The stick as a function of the time in ms, looked at `rate` times a second.
struct Run {
    int ups = 0, downs = 0, refused = 0;
    Why why = Why::None;
    double pressMs = 0;    // how long a button was down in all
    bool yHeld = true;     // in play the game never got the stick's up and down
    bool turnKept = true;  // no turn lost its sideways
    StickDpad stick;
    double at = 5000;

    Run& Go(double ms, double rate, const std::function<Thumb(double)>& thumb) {
        const double step = 1000 / rate;
        for (double t = 0; t < ms; t += step, at += step) {
            Thumb h = thumb(t);
            const double m = std::sqrt(h.x * h.x + h.y * h.y);
            if (m > 1) h.x /= m, h.y /= m;  // the stick's round rim
            const StickDpad::Out o = stick.Step(static_cast<float>(h.x), static_cast<float>(h.y), h.click, h.play, at);
            ups += o.pushed > 0;
            downs += o.pushed < 0;
            if (o.refused != Why::None) ++refused, why = o.refused;
            if (o.buttons) pressMs += step;
            if (h.play && !o.holdY) yHeld = false;
            if (o.holdX && std::fabs(h.x) > 0.5 * std::fabs(h.y) + 1e-6) turnKept = false;
        }
        return *this;
    }
    Run& Rest(double ms, double rate) {
        return Go(ms, rate, [](double) { return Thumb{}; });
    }
};
// Out in `travel` ms at `deg` from straight up (right is positive), held, back in the same time.
std::function<Thumb(double)> Push(double deg, double length, double travel, double hold) {
    return [=](double t) {
        const double out = t < travel ? t / travel : t < travel + hold ? 1 : std::max(0.0, 1 - (t - travel - hold) / travel);
        return Thumb{std::sin(deg * kRad) * length * out, std::cos(deg * kRad) * length * out};
    };
}
}  // namespace

int main() {
    std::mt19937 dice(7);
    auto any = [&](double from, double to) { return std::uniform_real_distribution<double>(from, to)(dice); };

    // --- A push ---
    {
        bool one = true, seen = true, held = true, down = true;
        for (const double rate : kRates)
            for (const double travel : {10.0, 40.0, 100.0, 200.0})
                for (double deg = -16; deg <= 16; deg += 4) {
                    Run r;
                    r.Rest(300, rate).Go(travel * 2 + 200, rate, Push(deg, 1, travel, 100)).Rest(300, rate);
                    one = one && r.ups == 1 && r.downs == 0 && r.refused == 0;
                    seen = seen && r.pressMs >= 100 && r.pressMs <= 140;
                    held = held && r.yHeld;
                    Run d;
                    d.Rest(300, rate).Go(travel * 2 + 200, rate, Push(180 + deg * 1.3, 1, travel, 100)).Rest(300, rate);
                    down = down && d.downs == 1 && d.ups == 0;
                }
        Check(one, "a push up, fast or slow, up to 16 degrees off, at 60 to 120 looks a second: one repair kit");
        Check(seen, "... and the game sees the button for about 120 ms");
        Check(down, "a push down, up to 21 degrees off: one scan");
        Check(held, "in play the game never gets the stick's up and down");
    }
    {
        // The game at 22 to 120 frames a second, wherever its reads fall: it sees each press, and sees it end.
        bool sees = true;
        for (const double fps : {22.0, 30.0, 60.0, 120.0})
            for (double late = 0; late < 1000 / fps; late += 3) {
                StickDpad s;
                int down = 0, edges = 0;
                bool was = false;
                double read = late;
                for (double t = 0; t < 900; t += 8.33) {
                    const Thumb h = t < 200 ? Thumb{} : Push(5, 1, 40, 400)(t - 200);
                    const auto o = s.Step(static_cast<float>(h.x), static_cast<float>(h.y), false, true, 5000 + t);
                    if (t < read) continue;
                    read += 1000 / fps;
                    const bool is = (o.buttons & kDpadUp) != 0;
                    down += is;
                    edges += is && !was;
                    was = is;
                }
                sees = sees && edges == 1 && down >= 2 && !was;
            }
        Check(sees, "a game that reads the pad 22 to 120 times a second sees one press, at least twice");
    }
    {
        Run r;
        r.Rest(300, 120).Go(3300, 120, Push(0, 1, 40, 3000)).Rest(100, 120);
        Check(r.ups == 1 && r.pressMs < 140, "held for three seconds: still one");
        Run twice;
        twice.Rest(300, 120).Go(240, 120, Push(0, 1, 40, 150)).Rest(200, 120).Go(240, 120, Push(0, 1, 40, 150)).Rest(700, 120);
        Check(twice.ups == 1 && twice.why == Why::TooSoon, "up twice within a second: one kit");
        twice.Go(240, 120, Push(0, 1, 40, 150));
        Check(twice.ups == 2, "... and after it the next");
        Run half;
        half.Rest(300, 120).Go(3000, 120, [](double t) { return Thumb{0, t < 200 ? 1.0 : t < 1400 ? 0.5 : t < 2000 ? 1.0 : 0.0}; });
        Check(half.ups == 1, "let go only half way and pushed again: one; it has to come back to the middle");
    }

    // --- Turning ---
    {
        int pushes = 0, turns = 0;
        bool kept = true, held = true;
        for (const double rate : kRates)
            for (int i = 0; i < 3000; ++i) {
                // How far, how fast out and back, for how long; the thumb's arc up or down; its shake; how the spring overshoots.
                const double far = any(0.1, 1), out = any(8, 500), hold = any(0, 900), back = any(8, 200), arc = any(-0.45, 0.45), shake = any(0, 0.06), over = any(0, 0.2);
                const double side = any(0, 1) < 0.5 ? -1 : 1;
                Run r;
                r.Rest(300, rate).Go(out + hold + back + 300, rate, [&](double t) {
                    double s = t < out ? t / out : t < out + hold ? 1 : 1 - (t - out - hold) / back;
                    if (s < 0) s = -over * std::exp(s) * std::sin(std::min(-s * 2, 3.14));
                    return Thumb{side * far * s + any(-shake, shake), far * s * arc + any(-shake, shake)};
                });
                pushes += r.ups + r.downs;
                kept = kept && r.turnKept;
                held = held && r.yHeld;
                ++turns;
            }
        Check(pushes == 0, std::to_string(turns) + " turns of every speed and length, bent up or down by up to 24 degrees, shaking: no push (" + std::to_string(pushes) + ")");
        Check(kept && held, "... and none of them lost its sideways");
    }
    {
        // Ten minutes of play: turns one after the other, back and forth, some without a rest between them.
        Run r;
        double x = 0, y = 0;
        r.Rest(300, 120);
        for (double t = 0; t < 600000;) {
            const double deg = (any(0, 1) < 0.5 ? 90 : -90) + any(-55, 55), len = any(0, 1) < 0.25 ? 0 : any(0.3, 1);  // to within 35 degrees of straight up
            const double tx = std::sin(deg * kRad) * len, ty = std::cos(deg * kRad) * len, move = any(20, 250), stay = any(0, 500), fx = x, fy = y;
            r.Go(move + stay, 120, [&](double s) {
                const double k = std::min(1.0, s / move);
                return Thumb{fx + (tx - fx) * k + any(-0.03, 0.03), fy + (ty - fy) * k + any(-0.03, 0.03)};
            });
            x = tx, y = ty;
            t += move + stay;
        }
        Check(r.ups == 0 && r.downs == 0, "ten minutes of wild turning, up to 35 degrees off straight up: no kit, no scan");
    }
    {
        bool none = true;
        for (const double rate : kRates)
            for (const double travel : {10.0, 60.0, 200.0})
                for (double deg = 24; deg <= 90; deg += 3)
                    for (const double side : {-1.0, 1.0})
                        for (const double len : {0.8, 0.9, 1.0}) {
                            Run r;
                            r.Rest(300, rate).Go(travel * 2 + 400, rate, Push(deg * side, len, travel, 400)).Go(travel * 2 + 400, rate, Push(180 + (deg + 6) * side, len, travel, 400));
                            none = none && r.ups == 0 && r.downs == 0;
                        }
        Check(none, "a sloppy diagonal, 24 degrees off or more (down: 30): nothing");
        // Turned right, then rolled along the rim to straight up and held there; and down.
        bool rolled = true;
        for (const double ms : {30.0, 100.0, 400.0})
            for (const double to : {0.0, 180.0}) {
                Run r;
                r.Rest(300, 120).Go(ms + 800, 120, [&](double t) {
                    const double deg = 90 + (to - 90) * std::min(1.0, std::max(0.0, t - 200) / ms);
                    return Thumb{std::sin(deg * kRad), std::cos(deg * kRad)};
                });
                rolled = rolled && r.ups == 0 && r.downs == 0 && r.why == Why::Sideways;
            }
        Check(rolled, "a turn rolled along the rim to straight up or down: nothing");
        // Through the middle right after a turn.
        auto turn = [](double t) { return Thumb{t < 200 ? 1.0 : 0.0, 0}; };
        Run fast;
        fast.Rest(300, 120).Go(230, 120, turn).Go(400, 120, Push(0, 1, 30, 300));
        Check(fast.ups == 0 && fast.why == Why::Turned, "up right after a turn: nothing, and the log can say why");
        Run calm;
        calm.Rest(300, 120).Go(400, 120, turn).Go(400, 120, Push(0, 1, 30, 300));
        Check(calm.ups == 1, "... a fifth of a second later it counts");
    }

    // --- The thumb ---
    {
        bool one = true, none = true;
        for (int i = 0; i < 400; ++i) {
            Run r;
            const auto push = Push(any(-4, 4), 0.95, 60, 1000);
            r.Rest(300, 120).Go(1200, 120, [&](double t) {
                const Thumb p = push(t);
                return Thumb{p.x + any(-0.07, 0.07), p.y + any(-0.08, 0.05)};
            });
            one = one && r.ups == 1;
            Run idle;
            idle.Go(3000, 120, [&](double) { return Thumb{any(-0.25, 0.25), any(-0.25, 0.25)}; });
            none = none && idle.ups == 0 && idle.downs == 0;
        }
        Check(one, "a thumb that shakes while it pushes: one");
        Check(none, "a thumb that shakes on the resting stick: nothing");
        Run creep;
        creep.Rest(300, 120).Go(2500, 120, [](double t) { return Thumb{0.05, std::min(1.0, t / 900)}; });
        Check(creep.ups == 0 && creep.why == Why::Slow, "a stick that creeps up over a second: nothing");
        Run tap;
        tap.Rest(300, 120).Go(400, 120, Push(0, 1, 15, 25));
        Check(tap.ups == 0, "only brushed, 25 ms at the top: nothing");
        // Target assist: a click tilts the stick with it.
        Run click;
        click.Rest(300, 120).Go(500, 120, [](double t) { return Thumb{0.1, t < 300 ? std::min(1.0, t / 50) * 0.95 : 0.0, t > 20 && t < 250}; });
        Check(click.ups == 0 && click.why == Why::Clicked, "a click of the stick that tilts it: nothing");
        click.Rest(500, 120).Go(400, 120, Push(0, 1, 30, 300));
        Check(click.ups == 1, "... and later a push counts again");
    }

    // --- Menus, lost controls ---
    {
        auto up = [](bool play) { return [play](double) { return Thumb{0, 1, false, play}; }; };
        auto rest = [](bool play) { return [play](double) { return Thumb{0, 0, false, play}; }; };
        StickDpad s;
        double t = 1000;
        auto look = [&](double y, bool play) { return s.Step(0, static_cast<float>(y), false, play, t += 8); };
        bool menu = true;
        for (int i = 0; i < 10; ++i) menu = menu && !look(0, false).holdY;
        for (int i = 0; i < 50; ++i) {
            const auto o = look(1, false);
            menu = menu && !o.holdY && !o.holdX && !o.buttons && !o.pushed;
        }
        Check(menu, "in a menu the right stick is the menu's");
        Run held;
        held.Go(300, 120, rest(false)).Go(300, 120, up(false)).Go(600, 120, up(true));
        Check(held.ups == 0 && held.why == Why::NotFromTheMiddle && held.yHeld, "pushed in the menu and still held as play goes on: nothing");
        held.Go(300, 120, rest(true)).Go(300, 120, up(true));
        Check(held.ups == 1, "... from the middle again it counts");
        // The menu opens in the middle of a press.
        for (int i = 0; i < 5; ++i) look(0, true);
        bool pressed = false;
        for (int i = 0; i < 12 && !pressed; ++i) pressed = look(1, true).buttons == kDpadUp;
        const auto first = look(1, false);
        bool kept = first.holdY && !first.buttons;
        for (int i = 0; i < 20; ++i) kept = look(0.9, false).holdY && kept;
        kept = kept && !look(0.1, false).holdY && !look(1, false).holdY;
        Check(pressed && kept, "a menu that opens in a push gets neither the button nor the stick, until it was back in the middle");
    }
    {
        StickDpad s;
        double t = 1000;
        for (int i = 0; i < 5; ++i) s.Step(0, 0, false, true, t += 8);
        for (int i = 0; i < 3; ++i) s.Step(0, 1, false, true, t += 8);
        int ups = 0;
        t += 400;  // the headset stood still
        for (int i = 0; i < 40; ++i) ups += s.Step(0, 1, false, true, t += 8).pushed;
        Check(ups == 0, "a push across a hitch: nothing");
        for (int i = 0; i < 5; ++i) s.Step(0, 0, false, true, t += 8);
        bool on = false;
        for (int i = 0; i < 12 && !on; ++i) on = s.Step(0, 1, false, true, t += 8).buttons != 0;
        s.Reset();
        bool off = true;
        for (int i = 0; i < 40; ++i) off = off && !s.Step(0, 1, false, true, t += 8).buttons;
        Check(on && off, "the controls lost: the button is up, and a held stick is no push afterwards");
        bool odd = true;
        const float nan = std::numeric_limits<float>::quiet_NaN();
        for (int i = 0; i < 40; ++i) odd = odd && !s.Step(nan, 1, false, true, t += 8).pushed && !s.Step(0, nan, false, true, t += 8).pushed;
        Check(odd, "nonsense from the stick is no push");
    }

    std::printf("stick_dpad_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
