#pragma once

// The launcher's drawings: thin lines from code, nothing of the game (docs/LAUNCHER-DESIGN.md), and the project's mark, the
// drawn eye with the galaxy.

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

// The large eye of Home in its instrument: the scale around it lights as the mod is installed, and the eye itself is dim until
// it is. `part` 0 to 1 of the scale, `strength` 0 to 1 of the eye.
inline void Eye(Canvas& canvas, const Rect& box, float part, float strength) {
    const float s = std::min(box.w, box.h) / 100;  // drawn on a grid of 100
    const Point c = box.Center();
    canvas.Mark(c, 40 * s, strength);
    constexpr int kStrokes = 72;
    const int lit = static_cast<int>(std::lround(std::clamp(part, 0.0f, 1.0f) * kStrokes));
    for (int i = 0; i < kStrokes; ++i) {  // from the top, clockwise
        const float turn = 6.2831853f * static_cast<float>(i) / kStrokes, x = std::sin(turn), y = -std::cos(turn);
        const float in = i % 18 == 0 ? 43.5f : i % 6 == 0 ? 45.0f : 46.3f;
        const Color ink = i < lit ? look::kAmber : i % 6 == 0 ? look::kLineHot : look::kLine;
        canvas.Line({c.x + x * in * s, c.y + y * in * s}, {c.x + x * 49 * s, c.y + y * 49 * s}, ink, i % 18 == 0 ? 1.6f : 1.1f);
    }
}

}  // namespace rv::ui::art
