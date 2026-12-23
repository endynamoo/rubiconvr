#pragma once

// The canvas of the kit (Kit.h) that really draws: Windows' own Direct2D and DirectWrite, into a picture in memory. The
// window shows that picture; `--shot` saves it as a PNG. So what a screenshot shows is what the window shows.
// Sizes come in units of 1/96 inch; lines and boxes are put on whole pixels, so a hairline is sharp at every scale.

#include <memory>
#include <string>

#include "launcher/Kit.h"

namespace rv::ui {

class Canvas2D : public Canvas {
public:
    Canvas2D();  // CoInitializeEx must have been called on this thread
    ~Canvas2D() override;
    bool Ready() const;  // false: Direct2D or DirectWrite is missing

    // A new picture of that many pixels, `scale` pixels to a unit, all in one colour. False when there is no memory for it.
    bool Start(int width, int height, float scale, Color ground);
    // Ends it. Then the pixels can be read: 32 bits each, blue first, top line first, no gaps.
    bool Finish();
    const void* Pixels() const;
    bool Save(const std::wstring& png) const;

    Size Measure(std::wstring_view text, Type type, float width = 0) override;
    void Text(std::wstring_view text, Type type, const Rect& box, Color color, Align align, bool wrap) override;
    void Fill(const Rect& box, Color color) override;
    void Frame(const Rect& box, Color color, float width) override;
    void Line(Point a, Point b, Color color, float width) override;
    void Outline(const Shape& shape, Color color, float width) override;
    void Solid(const Shape& shape, Color color) override;
    void Mark(Point center, float radius, float strength) override;
    bool Picture(const std::wstring& file, int frame, const Rect& box) override;
    void PushClip(const Rect& box) override;
    void PopClip() override;

private:
    struct Parts;
    std::unique_ptr<Parts> p_;
};

}  // namespace rv::ui
