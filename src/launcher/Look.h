#pragma once

// The launcher's look as tokens (docs/LAUNCHER-DESIGN.md says why): colours, type, spacing, lines. A cockpit
// instrument: warm black, thin lines, one accent. Every size is in units of 1/96 inch; the canvas turns them into
// pixels, so no page ever multiplies by the screen's scale itself. No Windows code.

#include <cstdint>

namespace rv::ui {

struct Color {
    float r = 0, g = 0, b = 0, a = 1;
};

constexpr Color Hex(uint32_t rgb, float alpha = 1.0f) {
    return {static_cast<float>((rgb >> 16) & 0xFF) / 255.0f, static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
            static_cast<float>(rgb & 0xFF) / 255.0f, alpha};
}

namespace look {

// --- Colours. Amber is the only one, and it means "this is lit" or "do this next". ----------------------------
constexpr Color kNight = Hex(0x0D0C0B);      // the side bar, the wells of sliders and boxes of text
constexpr Color kGround = Hex(0x151412);     // a page
constexpr Color kPanel = Hex(0x1F1D1A);      // a card
constexpr Color kPanelHot = Hex(0x2A2723);   // a card or row under the pointer
constexpr Color kLine = Hex(0x3B3732);       // rules and frames
constexpr Color kLineSoft = Hex(0x2A2723);   // between the rows of a list
constexpr Color kLineHot = Hex(0x7C756C);    // a button's frame; a frame under the pointer
constexpr Color kText = Hex(0xF1EDE7);       // what is read first
constexpr Color kDim = Hex(0xA39C92);        // what explains it
constexpr Color kFaint = Hex(0x6E675F);      // what is switched off
constexpr Color kAmber = Hex(0xFF8A1F);
constexpr Color kAmberHot = Hex(0xFFA550);
constexpr Color kAmberDeep = Hex(0xD46C0C);  // pressed
constexpr Color kOnAmber = Hex(0x14110E);    // words on amber

// --- Space: multiples of 4. -----------------------------------------------------------------------------------
constexpr float kGap = 8;        // between things that belong together
constexpr float kGapWide = 16;   // between buttons, between cards
constexpr float kSection = 28;   // above a heading
constexpr float kMargin = 40;    // a page's sides
constexpr float kTop = 34;       // a page's top
constexpr float kSideBar = 196;  // the bar with the pages' names
constexpr float kWindowW = 1000, kWindowH = 752;       // at the first start; Home fits without scrolling
constexpr float kWindowMinW = 720, kWindowMinH = 480;  // the least the player can make it
constexpr float kPageMax = 760;  // a page's text and rows are never wider than this

// --- Lines. ----------------------------------------------------------------------------------------------------
constexpr float kHair = 1;    // rules and frames
constexpr float kMark = 2;    // what is chosen, where the keyboard is
constexpr float kHeavy = 3;   // the lit page in the side bar

// --- Things to press. -------------------------------------------------------------------------------------------
constexpr float kButtonH = 36, kButtonMin = 104, kButtonPad = 20;
constexpr float kRowH = 48;       // a setting without a hint
constexpr float kScrollBar = 6;

}  // namespace look
}  // namespace rv::ui
