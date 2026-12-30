#include "gui/canvas.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace {

D2D1_COLOR_F toColor(Color c, float alpha) { return D2D1::ColorF(c, alpha); }
D2D1_ROUNDED_RECT rounded(const Box& b, float radius) {
    return D2D1::RoundedRect(D2D1::RectF(b.x, b.y, b.right(), b.bottom()), radius, radius);
}

std::wstring toWide(const std::string& text) {
    if (text.empty()) return L"";
    int length = static_cast<int>(text.size());
    int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), length, nullptr, 0);
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), length, result.data(), size);
    return result;
}

}  // namespace

bool Canvas::create() {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.GetAddressOf()))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(write_.GetAddressOf())))) return false;
    Ptr<IDWriteFontCollection> fonts;
    UINT32 index = 0;
    BOOL found = FALSE;  // Windows 10 may not have the newer font
    if (SUCCEEDED(write_->GetSystemFontCollection(fonts.GetAddressOf()))) fonts->FindFamilyName(L"Cascadia Mono", &index, &found);
    if (found) mono_ = L"Cascadia Mono";
    D2D1_STROKE_STYLE_PROPERTIES caps = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND);
    return SUCCEEDED(factory_->CreateStrokeStyle(caps, nullptr, 0, round_.GetAddressOf()));
}

void Canvas::target(ID2D1RenderTarget* target) {
    solid_.Reset();
    glows_.clear();
    gradients_.clear();
    background_.Reset();
    target_ = target;
    if (target_) target_->CreateSolidColorBrush(D2D1::ColorF(0), solid_.GetAddressOf());
}

ID2D1SolidColorBrush* Canvas::brush(Color c, float alpha) {
    solid_->SetColor(toColor(c, alpha));
    return solid_.Get();
}

void Canvas::background(float width, float height, Color back, Color dots, float alpha) {
    D2D1_SIZE_U size = target_->GetPixelSize();
    if (!background_ || background_->GetPixelSize().width != size.width || background_->GetPixelSize().height != size.height) {
        background_.Reset();
        Ptr<ID2D1BitmapRenderTarget> picture;
        if (FAILED(target_->CreateCompatibleRenderTarget(D2D1::SizeF(width, height), size, picture.GetAddressOf()))) return;
        Ptr<ID2D1SolidColorBrush> paint;
        if (FAILED(picture->CreateSolidColorBrush(toColor(dots, alpha), paint.GetAddressOf()))) return;
        picture->BeginDraw();
        picture->Clear(toColor(back, 1));
        for (float y = 14; y < height; y += 22) {
            for (float x = 14; x < width; x += 22) picture->FillRectangle(D2D1::RectF(x, y, x + 1, y + 1), paint.Get());
        }
        if (FAILED(picture->EndDraw())) return;
        picture->GetBitmap(background_.GetAddressOf());
    }
    target_->DrawBitmap(background_.Get(), D2D1::RectF(0, 0, width, height));
}

void Canvas::fill(const Box& b, Color c, float alpha, float radius) {
    if (b.w <= 0 || b.h <= 0) return;
    if (radius == 0) {  // much cheaper than a rounded one
        target_->FillRectangle(D2D1::RectF(b.x, b.y, b.right(), b.bottom()), brush(c, alpha));
        return;
    }
    target_->FillRoundedRectangle(rounded(b, radius), brush(c, alpha));
}

void Canvas::outline(const Box& b, Color c, float alpha, float radius, float width) {
    Box inner{b.x + 0.5f, b.y + 0.5f, b.w - 1, b.h - 1};  // on whole pixels, so it stays sharp
    if (inner.w <= 0 || inner.h <= 0) return;
    target_->DrawRoundedRectangle(rounded(inner, radius), brush(c, alpha), width);
}

void Canvas::gradient(const Box& b, Color top, float topAlpha, Color bottom, float bottomAlpha, float radius) {
    if (b.w <= 0 || b.h <= 0) return;
    Ptr<ID2D1LinearGradientBrush>& paint = gradients_[{top, topAlpha, bottom, bottomAlpha}];
    if (!paint) {
        D2D1_GRADIENT_STOP stops[] = {{0, toColor(top, topAlpha)}, {1, toColor(bottom, bottomAlpha)}};
        Ptr<ID2D1GradientStopCollection> list;
        if (FAILED(target_->CreateGradientStopCollection(stops, 2, list.GetAddressOf()))) return;
        if (FAILED(target_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(), D2D1::Point2F()),
                                                      list.Get(), paint.GetAddressOf()))) return;
    }
    paint->SetStartPoint(D2D1::Point2F(0, b.y));
    paint->SetEndPoint(D2D1::Point2F(0, b.bottom()));
    target_->FillRoundedRectangle(rounded(b, radius), paint.Get());
}

void Canvas::line(float x1, float y1, float x2, float y2, Color c, float alpha, float width) {
    target_->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brush(c, alpha), width);
}

void Canvas::disc(float x, float y, float radius, Color c, float alpha) {
    target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), radius, radius), brush(c, alpha));
}

void Canvas::ring(float x, float y, float radius, Color c, float alpha, float width) {
    target_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), radius, radius), brush(c, alpha), width);
}

void Canvas::arc(float x, float y, float radius, float from, float to, Color c, float alpha, float width) {
    if (to - from < 0.1f) return;
    auto point = [&](float degrees) {
        float a = degrees * 3.14159265f / 180;
        return D2D1::Point2F(x + radius * std::cos(a), y + radius * std::sin(a));
    };
    Ptr<ID2D1PathGeometry> path;
    Ptr<ID2D1GeometrySink> sink;
    if (FAILED(factory_->CreatePathGeometry(path.GetAddressOf())) || FAILED(path->Open(sink.GetAddressOf()))) return;
    sink->BeginFigure(point(from), D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddArc(D2D1::ArcSegment(point(to), D2D1::SizeF(radius, radius), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                  to - from > 180 ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close())) return;
    target_->DrawGeometry(path.Get(), brush(c, alpha), width, round_.Get());
}

void Canvas::glow(float x, float y, float radius, Color c, float alpha) {
    Ptr<ID2D1Bitmap>& light = glows_[c];
    if (!light) {  // one picture for every size
        constexpr float kSize = 64;
        D2D1_GRADIENT_STOP stops[] = {{0, toColor(c, 0.9f)}, {0.25f, toColor(c, 0.38f)}, {0.6f, toColor(c, 0.09f)}, {1, toColor(c, 0)}};
        Ptr<ID2D1BitmapRenderTarget> picture;
        Ptr<ID2D1GradientStopCollection> list;
        Ptr<ID2D1RadialGradientBrush> paint;
        if (FAILED(target_->CreateCompatibleRenderTarget(D2D1::SizeF(2 * kSize, 2 * kSize), picture.GetAddressOf()))) return;
        if (FAILED(picture->CreateGradientStopCollection(stops, 4, list.GetAddressOf()))) return;
        if (FAILED(picture->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(D2D1::Point2F(kSize, kSize), D2D1::Point2F(), kSize, kSize), list.Get(),
                paint.GetAddressOf()))) return;
        picture->BeginDraw();
        picture->Clear(D2D1::ColorF(0, 0));
        picture->FillRectangle(D2D1::RectF(0, 0, 2 * kSize, 2 * kSize), paint.Get());
        if (FAILED(picture->EndDraw())) return;
        picture->GetBitmap(light.GetAddressOf());
    }
    target_->DrawBitmap(light.Get(), D2D1::RectF(x - radius, y - radius, x + radius, y + radius), std::clamp(alpha, 0.0f, 1.0f));
}

void Canvas::halo(float x, float y, float radius, float thickness, Color c, float alpha) {
    float outer = radius + thickness;
    float edge = radius / outer;
    Ptr<ID2D1RadialGradientBrush> paint;  // its stops depend on the size, so it is not kept
    D2D1_GRADIENT_STOP stops[] = {
        {0, toColor(c, 0)}, {edge * 0.72f, toColor(c, 0.02f)}, {edge * 0.93f, toColor(c, 0.20f)},
        {edge, toColor(mix(c, 0xFFFFFF, 0.45), 0.85f)}, {edge + (1 - edge) * 0.12f, toColor(c, 0.42f)},
        {edge + (1 - edge) * 0.45f, toColor(c, 0.12f)}, {1, toColor(c, 0)}};
    Ptr<ID2D1GradientStopCollection> list;
    if (FAILED(target_->CreateGradientStopCollection(stops, static_cast<UINT32>(std::size(stops)), list.GetAddressOf()))) return;
    if (FAILED(target_->CreateRadialGradientBrush(
            D2D1::RadialGradientBrushProperties(D2D1::Point2F(x, y), D2D1::Point2F(), outer, outer), list.Get(), paint.GetAddressOf()))) return;
    paint->SetOpacity(alpha);
    target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), outer, outer), paint.Get());
}

IDWriteTextFormat* Canvas::format(const Style& s) {
    auto key = std::make_tuple(static_cast<int>(s.font), static_cast<int>(std::lround(s.size * 4)), s.bold, static_cast<int>(s.align), s.wrap);
    Ptr<IDWriteTextFormat>& f = formats_[key];
    if (f) return f.Get();
    const wchar_t* family = s.font == Font::Mono ? mono_ : s.font == Font::Icon ? L"Segoe MDL2 Assets" : L"Segoe UI";
    write_->CreateTextFormat(family, nullptr, s.bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, s.size, L"en-us", f.GetAddressOf());
    if (!f) return nullptr;
    f->SetTextAlignment(s.align == Align::Center ? DWRITE_TEXT_ALIGNMENT_CENTER
                        : s.align == Align::Right ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
    f->SetParagraphAlignment(s.wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    f->SetWordWrapping(s.wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    Ptr<IDWriteInlineObject> dots;
    if (SUCCEEDED(write_->CreateEllipsisTrimmingSign(f.Get(), dots.GetAddressOf()))) f->SetTrimming(&trimming, dots.Get());
    return f.Get();
}

IDWriteTextLayout* Canvas::layout(const std::string& utf8, const Style& s, float width, float height) {
    IDWriteTextFormat* f = format(s);
    if (!f) return nullptr;
    if (layouts_.size() > 2000) layouts_.clear();  // texts change all the time, so old ones must go
    Ptr<IDWriteTextLayout>& result = layouts_[{f, width, height, utf8}];
    if (!result) {
        std::wstring wide = toWide(utf8);
        write_->CreateTextLayout(wide.c_str(), static_cast<UINT32>(wide.size()), f, width, height, result.GetAddressOf());
    }
    return result.Get();
}

void Canvas::text(const Box& b, const std::string& utf8, const Style& s) {
    if (b.w <= 0 || b.h <= 0 || utf8.empty()) return;
    if (IDWriteTextLayout* words = layout(utf8, s, b.w, b.h)) {
        target_->DrawTextLayout(D2D1::Point2F(b.x, b.y), words, brush(s.color, s.alpha), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
}

float Canvas::textWidth(const std::string& utf8, const Style& s) {
    IDWriteTextLayout* words = layout(utf8, s, 10000, 100);
    if (!words) return 0;
    DWRITE_TEXT_METRICS m{};
    words->GetMetrics(&m);
    return m.widthIncludingTrailingWhitespace;
}
