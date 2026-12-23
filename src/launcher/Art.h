#pragma once

// The launcher's drawings: thin lines from code, nothing of the game (docs/LAUNCHER-DESIGN.md). The eye is our icon's
// (tools/make_icon.py): two circles, one for each of your eyes, and what they share is the eye.

#include <cmath>
#include <string_view>

#include "launcher/Kit.h"

namespace rv::ui::art {

// The icons of the side bar, on a grid of 24.
inline const char* PageIcon(std::wstring_view page) {
    if (page == L"Home") return "M2.5 12 C7 5.5 17 5.5 21.5 12 C17 18.5 7 18.5 2.5 12 Z O12 12 3.2";
    if (page == L"Graphics") return "M3 5 L21 5 L21 16.5 L3 16.5 Z M8.5 20 L15.5 20 M12 16.5 L12 20 M6 13.5 L10 9.5 L13 12.5 L15 10.5 L18 13.5";
    if (page == L"Headset") return "M3 8 L21 8 L21 17 L15.5 17 C14.5 14.6 9.5 14.6 8.5 17 L3 17 Z M6 8 C7 4.6 17 4.6 18 8";
    if (page == L"Comfort") return "M3 12 L8.5 12 M15.5 12 L21 12 O12 12 3.5 M12 3 L12 5 M5.6 5.6 L7 7 M18.4 5.6 L17 7";
    if (page == L"Combat") return "O12 12 6.5 M12 2.5 L12 8 M12 16 L12 21.5 M2.5 12 L8 12 M16 12 L21.5 12";
    if (page == L"Controls") return "O9 9 5.5 O9 9 2 M12.5 13.4 L17.5 21 M14 4 C18 6 18.5 11 16 14.5 L20 20";
    if (page == L"System") return "M4 5 L20 5 L20 10 L4 10 Z M4 14 L20 14 L20 19 L4 19 Z M7 7.5 L8 7.5 M7 16.5 L8 16.5 M12 7.5 L17 7.5 M12 16.5 L17 16.5";
    if (page == L"Update") return "M12 3 L12 15 M7 10.5 L12 15.5 L17 10.5 M4 20 L20 20";
    if (page == L"Report") return "M5.5 3 L14.5 3 L18.5 7 L18.5 21 L5.5 21 Z M12 9 L12 14.5 M12 17.4 L12 17.8";
    if (page == L"Help") return "O12 12 9 M9.2 9.4 C9.4 5.8 15 6 14.7 9.6 C14.5 11.6 12 11.8 12 14 M12 17 L12 17.4";
    return "M5 12 L19 12";
}

inline void Icon(Canvas& canvas, std::wstring_view page, const Rect& box, Color color) {
    canvas.Outline(FitShape(MakeShape(PageIcon(page)), {24, 24}, box), color, 1.35f);
}

inline Shape Ring(Point center, float radius) {
    Step ring;
    ring.kind = Step::Circle, ring.p = center, ring.r = radius;
    return {ring};
}

// The large eye of Home, an instrument: it opens as the mod is installed and lights when you can play.
// `open` 0 (shut) to 1, `lit`: amber.
inline void Eye(Canvas& canvas, const Rect& box, float open, bool lit) {
    const float s = std::min(box.w, box.h) / 100;  // drawn on a grid of 100
    const Point c = box.Center();
    auto at = [&](float x, float y) { return Point{c.x + x * s, c.y + y * s}; };
    constexpr float kTurn = 6.2831853f;

    for (int i = 0; i < 72; ++i) {  // the outer scale
        const float turn = kTurn * static_cast<float>(i) / 72, x = std::cos(turn), y = std::sin(turn);
        const float in = i % 18 == 0 ? 43.0f : i % 6 == 0 ? 45.0f : 46.5f;
        canvas.Line(at(x * in, y * in), at(x * 48, y * 48), i % 6 == 0 ? look::kLineHot : look::kLine, 1);
    }
    for (float side : {-1.0f, 1.0f}) {
        canvas.Outline(Ring(at(side * 11.5f, 0), 27 * s), look::kLine, 1);
        for (float step : {-9.0f, 0.0f, 9.0f}) {
            canvas.Line(at(side * 41, step), at(side * (step == 0 ? 37.5f : 39.5f), step), look::kLineHot, 1);
        }
    }

    const float lid = 3.0f + 27.0f * std::clamp(open, 0.0f, 1.0f);  // the curve's handles: a lid is 3/4 of it high
    const Point left = at(-35, 0), right = at(35, 0);
    Shape almond(4);
    almond[0].p = left;
    almond[1].kind = almond[2].kind = Step::Curve;
    almond[1].a = at(-18, -lid), almond[1].b = at(18, -lid), almond[1].p = right;
    almond[2].a = at(18, lid), almond[2].b = at(-18, lid), almond[2].p = left;
    almond[3].kind = Step::Close;
    canvas.Solid(almond, look::kGround);
    canvas.Outline(almond, lit ? look::kText : look::kLineHot, 1.6f);
    const float r = std::min(15.0f, lid * 0.75f - 2.5f);
    if (r < 3) return;
    const Color iris = lit ? look::kAmber : look::kLineHot;
    canvas.Outline(Ring(c, r * s), iris, 1.6f);
    for (int i = 0; i < 24; ++i) {
        const float turn = kTurn * (static_cast<float>(i) + 0.5f) / 24, x = std::cos(turn), y = std::sin(turn);
        canvas.Line(at(x * r * 0.62f, y * r * 0.62f), at(x * r * 0.84f, y * r * 0.84f), iris, 1);
    }
    canvas.Solid(Ring(c, r * 0.34f * s), iris);
}

}  // namespace rv::ui::art
