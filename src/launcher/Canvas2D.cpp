// Canvas2D.h: Direct2D and DirectWrite into a picture in memory (WIC). Drawn by the processor, not the graphics card: a
// page takes a few milliseconds, there is no device to lose, and nothing competes with the game.
#include <windows.h>

#include <d2d1.h>
#include <dwrite_1.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cmath>
#include <map>
#include <tuple>
#include <vector>

#include "launcher/Canvas2D.h"

namespace rv::ui {
namespace {

using Microsoft::WRL::ComPtr;

// The type sizes (docs/LAUNCHER-DESIGN.md). Bahnschrift, the road-sign face that comes with Windows 10 and 11, for what
// is read like an instrument; Segoe UI, Windows' own, for sentences. Without Bahnschrift, Segoe UI does it all.
struct Face {
    const wchar_t* family;
    DWRITE_FONT_WEIGHT weight;
    float size;
    float line;     // the height of a line
    float spacing;  // between letters
    bool capitals;
};
constexpr const wchar_t* kSign = L"Bahnschrift";
constexpr const wchar_t* kPlain = L"Segoe UI";
constexpr Face kFaces[] = {
    {kSign, DWRITE_FONT_WEIGHT_SEMI_BOLD, 26, 34, 5.0f, true},   // Hero
    {kSign, DWRITE_FONT_WEIGHT_SEMI_BOLD, 26, 34, 0.3f, false},  // Title
    {kSign, DWRITE_FONT_WEIGHT_SEMI_BOLD, 12, 18, 1.6f, true},   // Head
    {kPlain, DWRITE_FONT_WEIGHT_SEMI_BOLD, 14, 20, 0, false},    // Strong
    {kPlain, DWRITE_FONT_WEIGHT_NORMAL, 14, 21, 0, false},       // Body
    {kPlain, DWRITE_FONT_WEIGHT_NORMAL, 12.5f, 17, 0, false},    // Small
    {kSign, DWRITE_FONT_WEIGHT_NORMAL, 14, 20, 0.4f, false},     // Button
    {kSign, DWRITE_FONT_WEIGHT_NORMAL, 14, 20, 0.2f, false},     // Number
    {kSign, DWRITE_FONT_WEIGHT_LIGHT, 40, 48, 0, false},         // Big
    {L"Consolas", DWRITE_FONT_WEIGHT_NORMAL, 12, 16, 0, false},  // Mono
};
static_assert(sizeof(kFaces) / sizeof(kFaces[0]) == static_cast<size_t>(Type::Count));

D2D1_COLOR_F Ink(Color c) { return D2D1::ColorF(c.r, c.g, c.b, c.a); }

}  // namespace

struct Canvas2D::Parts {
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> write;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IDWriteTextFormat> formats[static_cast<size_t>(Type::Count)];
    ComPtr<IDWriteTypography> digits;  // every digit equally wide
    ComPtr<IDWriteInlineObject> dots[static_cast<size_t>(Type::Count)];
    ComPtr<IWICBitmap> bitmap;
    ComPtr<ID2D1RenderTarget> target;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<ID2D1StrokeStyle> round;
    ComPtr<IWICBitmapSource> mark;       // the drawn eye out of our own resources (Launcher.rc), as it is
    ComPtr<ID2D1BitmapBrush> markBrush;  // the same in the size last asked for, for `target`
    UINT markPixels = 0;

    bool LoadMark() {
        if (mark) return true;
        HMODULE self = GetModuleHandleW(nullptr);
        HRSRC found = FindResourceW(self, MAKEINTRESOURCEW(2), RT_RCDATA);
        HGLOBAL held = found ? LoadResource(self, found) : nullptr;
        void* bytes = held ? LockResource(held) : nullptr;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> pixels;
        return bytes && SUCCEEDED(wic->CreateStream(&stream)) &&
               SUCCEEDED(stream->InitializeFromMemory(static_cast<BYTE*>(bytes), SizeofResource(self, found))) &&
               SUCCEEDED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) &&
               SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(wic->CreateFormatConverter(&pixels)) &&
               SUCCEEDED(pixels->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                            WICBitmapPaletteTypeCustom)) &&
               SUCCEEDED(pixels.As(&mark));
    }
    std::vector<uint8_t> pixels;
    int width = 0, height = 0;
    float scale = 1;
    std::map<std::tuple<std::wstring, int, int>, Size> measured;

    float Snap(float v) const { return std::round(v * scale) / scale; }
    float Thick(float v) const { return std::max(1.0f, std::round(v * scale)) / scale; }

    // On whole pixels; what is thin (a line drawn as a box) keeps one thickness everywhere.
    D2D1_RECT_F OnPixels(const Rect& r) const {
        const float x = Snap(r.x), y = Snap(r.y);
        const float right = r.w <= 3 ? x + Thick(r.w) : Snap(r.Right()), bottom = r.h <= 3 ? y + Thick(r.h) : Snap(r.Bottom());
        return D2D1::RectF(x, y, right, bottom);
    }

    ComPtr<IDWriteTextLayout> Layout(std::wstring_view text, Type type, float w, float h) {
        const size_t at = static_cast<size_t>(type);
        ComPtr<IDWriteTextLayout> layout;
        std::wstring capitals;
        if (kFaces[at].capitals && !text.empty()) {
            capitals = text;
            CharUpperBuffW(capitals.data(), static_cast<DWORD>(capitals.size()));
            text = capitals;
        }
        const UINT32 length = static_cast<UINT32>(text.size());
        if (!formats[at] || FAILED(write->CreateTextLayout(text.data(), length, formats[at].Get(), w, h, &layout))) return {};
        const DWRITE_TEXT_RANGE all{0, length};
        if (kFaces[at].spacing != 0) {
            ComPtr<IDWriteTextLayout1> layout1;
            if (SUCCEEDED(layout.As(&layout1))) layout1->SetCharacterSpacing(0, kFaces[at].spacing, 0, all);
        }
        if ((type == Type::Number || type == Type::Big) && digits) layout->SetTypography(digits.Get(), all);
        return layout;
    }

    ComPtr<ID2D1PathGeometry> Geometry(const Shape& shape) {
        ComPtr<ID2D1PathGeometry> path;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(d2d->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) return {};
        bool open = false;
        Point last;
        auto begin = [&](Point at) {
            if (!open) sink->BeginFigure({at.x, at.y}, D2D1_FIGURE_BEGIN_FILLED), open = true;
        };
        auto end = [&](bool closed) {
            if (open) sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN), open = false;
        };
        for (const Step& s : shape) {
            switch (s.kind) {
                case Step::Move: end(false), last = s.p; break;
                case Step::Line: begin(last), sink->AddLine({s.p.x, s.p.y}), last = s.p; break;
                case Step::Curve:
                    begin(last), sink->AddBezier({{s.a.x, s.a.y}, {s.b.x, s.b.y}, {s.p.x, s.p.y}}), last = s.p;
                    break;
                case Step::Close: end(true); break;
                case Step::Circle: {
                    end(false);
                    sink->BeginFigure({s.p.x - s.r, s.p.y}, D2D1_FIGURE_BEGIN_FILLED);
                    const D2D1_SIZE_F r{s.r, s.r};
                    for (float x : {s.p.x + s.r, s.p.x - s.r}) {
                        sink->AddArc({{x, s.p.y}, r, 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL});
                    }
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    break;
                }
            }
        }
        end(false);
        return SUCCEEDED(sink->Close()) ? path : nullptr;
    }
};

Canvas2D::Canvas2D() : p_(std::make_unique<Parts>()) {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, p_->d2d.GetAddressOf())) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(p_->write.GetAddressOf()))) ||
        FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&p_->wic)))) {
        p_->wic.Reset();
        return;
    }
    ComPtr<IDWriteFontCollection> fonts;
    UINT32 index = 0;
    BOOL sign = FALSE;
    if (SUCCEEDED(p_->write->GetSystemFontCollection(&fonts))) fonts->FindFamilyName(kSign, &index, &sign);
    for (size_t i = 0; i < static_cast<size_t>(Type::Count); ++i) {
        const Face& face = kFaces[i];
        ComPtr<IDWriteTextFormat>& format = p_->formats[i];
        const wchar_t* family = std::wstring_view(face.family) == kSign && !sign ? kPlain : face.family;
        if (FAILED(p_->write->CreateTextFormat(family, nullptr, face.weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                               face.size, L"en-us", &format))) {
            p_->wic.Reset();
            return;
        }
        format->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, face.line, face.line / 2 + face.size * 0.36f);
        p_->write->CreateEllipsisTrimmingSign(format.Get(), &p_->dots[i]);
    }
    if (SUCCEEDED(p_->write->CreateTypography(&p_->digits))) p_->digits->AddFontFeature({DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1});
    const auto style = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    p_->d2d->CreateStrokeStyle(style, nullptr, 0, &p_->round);
}

Canvas2D::~Canvas2D() = default;

bool Canvas2D::Ready() const { return p_->wic != nullptr; }

bool Canvas2D::Start(int width, int height, float scale, Color ground) {
    if (!Ready() || width <= 0 || height <= 0) return false;
    Parts& p = *p_;
    if (!p.bitmap || p.width != width || p.height != height || !p.target) {
        p.target.Reset(), p.brush.Reset(), p.markBrush.Reset(), p.bitmap.Reset();
        p.width = width, p.height = height;
        const auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                                                        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (FAILED(p.wic->CreateBitmap(static_cast<UINT>(width), static_cast<UINT>(height), GUID_WICPixelFormat32bppPBGRA,
                                       WICBitmapCacheOnLoad, &p.bitmap)) ||
            FAILED(p.d2d->CreateWicBitmapRenderTarget(p.bitmap.Get(), props, &p.target)) ||
            FAILED(p.target->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0), &p.brush))) {
            p.target.Reset(), p.bitmap.Reset();
            return false;
        }
    }
    if (p.scale != scale) p.measured.clear();
    p.scale = scale;
    p.target->SetDpi(96 * scale, 96 * scale);
    p.target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    p.target->BeginDraw();
    p.target->Clear(Ink(ground));
    return true;
}

bool Canvas2D::Finish() {
    Parts& p = *p_;
    if (!p.target) return false;
    if (FAILED(p.target->EndDraw())) {
        p.target.Reset(), p.markBrush.Reset();  // made again at the next Start
        return false;
    }
    const UINT stride = static_cast<UINT>(p.width) * 4;
    p.pixels.resize(static_cast<size_t>(stride) * static_cast<size_t>(p.height));
    return SUCCEEDED(p.bitmap->CopyPixels(nullptr, stride, static_cast<UINT>(p.pixels.size()), p.pixels.data()));
}

const void* Canvas2D::Pixels() const { return p_->pixels.empty() ? nullptr : p_->pixels.data(); }

bool Canvas2D::Save(const std::wstring& png) const {
    IWICImagingFactory* wic = p_->wic.Get();
    if (!wic || !p_->bitmap) return false;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IWICFormatConverter> plain;  // without the alpha channel: every pixel is solid
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    return SUCCEEDED(wic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(png.c_str(), GENERIC_WRITE)) &&
           SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
           SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
           SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
           SUCCEEDED(frame->SetSize(static_cast<UINT>(p_->width), static_cast<UINT>(p_->height))) &&
           SUCCEEDED(frame->SetPixelFormat(&format)) && SUCCEEDED(wic->CreateFormatConverter(&plain)) &&
           SUCCEEDED(plain->Initialize(p_->bitmap.Get(), format, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) &&
           SUCCEEDED(frame->WriteSource(plain.Get(), nullptr)) && SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}

Size Canvas2D::Measure(std::wstring_view text, Type type, float width) {
    if (text.empty()) return {0, kFaces[static_cast<size_t>(type)].line};
    Parts& p = *p_;
    const auto key = std::make_tuple(std::wstring(text), static_cast<int>(type), static_cast<int>(width * 16));
    if (const auto known = p.measured.find(key); known != p.measured.end()) return known->second;
    Size size;
    if (const auto layout = p.Layout(text, type, width > 0 ? width : 100000.0f, 100000.0f)) {
        layout->SetWordWrapping(width > 0 ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TEXT_METRICS m{};
        if (SUCCEEDED(layout->GetMetrics(&m))) size = {m.width, m.height};
    }
    if (p.measured.size() > 4000) p.measured.clear();
    p.measured.emplace(key, size);
    return size;
}

void Canvas2D::Text(std::wstring_view text, Type type, const Rect& box, Color color, Align align, bool wrap) {
    Parts& p = *p_;
    if (!p.target || text.empty()) return;
    // A hair wider than measured, so a text that just fits is never broken or dotted.
    const float spare = 0.75f;
    const auto layout = p.Layout(text, type, box.w + spare, box.h);
    if (!layout) return;
    layout->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    layout->SetTextAlignment(align == Align::Left     ? DWRITE_TEXT_ALIGNMENT_LEADING
                             : align == Align::Center ? DWRITE_TEXT_ALIGNMENT_CENTER
                                                      : DWRITE_TEXT_ALIGNMENT_TRAILING);
    layout->SetParagraphAlignment(wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (!wrap) {
        const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        layout->SetTrimming(&trimming, p.dots[static_cast<size_t>(type)].Get());
    }
    // The space after the last letter would push centred capitals to the left.
    const float shift = align == Align::Center ? kFaces[static_cast<size_t>(type)].spacing / 2 : 0;
    const float x = box.x + shift - (align == Align::Center ? spare / 2 : align == Align::Right ? spare : 0);
    p.brush->SetColor(Ink(color));
    p.target->DrawTextLayout({x, box.y}, layout.Get(), p.brush.Get());
}

void Canvas2D::Fill(const Rect& box, Color color) {
    if (!p_->target || box.w <= 0 || box.h <= 0) return;
    p_->brush->SetColor(Ink(color));
    p_->target->FillRectangle(p_->OnPixels(box), p_->brush.Get());
}

void Canvas2D::Frame(const Rect& box, Color color, float width) {
    if (!p_->target || box.w <= 0 || box.h <= 0) return;
    D2D1_RECT_F r = p_->OnPixels(box);
    const float w = p_->Thick(width);
    r.left += w / 2, r.top += w / 2, r.right -= w / 2, r.bottom -= w / 2;
    p_->brush->SetColor(Ink(color));
    p_->target->DrawRectangle(r, p_->brush.Get(), w);
}

void Canvas2D::Line(Point a, Point b, Color color, float width) {
    if (!p_->target) return;
    p_->brush->SetColor(Ink(color));
    p_->target->DrawLine({a.x, a.y}, {b.x, b.y}, p_->brush.Get(), width, p_->round.Get());
}

void Canvas2D::Outline(const Shape& shape, Color color, float width) {
    if (!p_->target) return;
    if (const auto path = p_->Geometry(shape)) {
        p_->brush->SetColor(Ink(color));
        p_->target->DrawGeometry(path.Get(), p_->brush.Get(), width, p_->round.Get());
    }
}

void Canvas2D::Solid(const Shape& shape, Color color) {
    if (!p_->target) return;
    if (const auto path = p_->Geometry(shape)) {
        p_->brush->SetColor(Ink(color));
        p_->target->FillGeometry(path.Get(), p_->brush.Get());
    }
}

void Canvas2D::Mark(Point center, float radius, float strength) {
    Parts& p = *p_;
    if (!p.target || radius <= 0 || !p.LoadMark()) return;
    const UINT pixels = static_cast<UINT>(std::ceil(2 * radius * p.scale));
    if (!p.markBrush || p.markPixels != pixels) {
        // Made smaller by averaging, once for each size: the drawing's fine lines would flicker otherwise.
        ComPtr<IWICBitmapScaler> scaler;
        ComPtr<ID2D1Bitmap> bitmap;
        const auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
        p.markBrush.Reset(), p.markPixels = pixels;
        if (FAILED(p.wic->CreateBitmapScaler(&scaler)) || FAILED(scaler->Initialize(p.mark.Get(), pixels, pixels, WICBitmapInterpolationModeFant)) ||
            FAILED(p.target->CreateBitmapFromWicBitmap(scaler.Get(), &props, &bitmap)) ||
            FAILED(p.target->CreateBitmapBrush(bitmap.Get(), &p.markBrush))) {
            p.markBrush.Reset();
            return;
        }
    }
    const float unit = 2 * radius / static_cast<float>(pixels);  // of the picture's pixels, in ours
    p.markBrush->SetTransform(D2D1::Matrix3x2F::Scale(unit, unit) * D2D1::Matrix3x2F::Translation(center.x - radius, center.y - radius));
    p.markBrush->SetOpacity(std::clamp(strength, 0.0f, 1.0f));
    p.target->FillEllipse({{center.x, center.y}, radius, radius}, p.markBrush.Get());
}

void Canvas2D::PushClip(const Rect& box) {
    if (p_->target) p_->target->PushAxisAlignedClip(p_->OnPixels(box), D2D1_ANTIALIAS_MODE_ALIASED);
}

void Canvas2D::PopClip() {
    if (p_->target) p_->target->PopAxisAlignedClip();
}

}  // namespace rv::ui
