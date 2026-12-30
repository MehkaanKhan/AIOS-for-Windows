// Small drawing helpers on top of Direct2D and DirectWrite. All sizes are in DIPs, so the
// window looks the same on every screen resolution.
#pragma once
#include <windows.h>

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <map>
#include <string>
#include <tuple>

#include "client/screen.h"  // Color, mix

struct Box {
    float x = 0, y = 0, w = 0, h = 0;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
    float midX() const { return x + w / 2; }
    float midY() const { return y + h / 2; }
    bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

enum class Font { Sans, Mono, Icon };
enum class Align { Left, Center, Right };

struct Style {
    float size = 13;
    Color color = 0xE8ECEF;
    Font font = Font::Sans;
    bool bold = false;
    Align align = Align::Left;
    float alpha = 1;
    bool wrap = false;
};

class Canvas {
public:
    bool create();  // the factories that every window needs
    ID2D1Factory* factory() const { return factory_.Get(); }
    void target(ID2D1RenderTarget* target);  // forgets everything made for the old target
    ID2D1RenderTarget* target() const { return target_; }

    // A plain colour with a pattern of dots. It is drawn once and then reused.
    void background(float width, float height, Color back, Color dots, float alpha);
    void fill(const Box& b, Color c, float alpha = 1, float radius = 0);
    void outline(const Box& b, Color c, float alpha = 1, float radius = 0, float width = 1);
    void gradient(const Box& b, Color top, float topAlpha, Color bottom, float bottomAlpha, float radius = 0);
    void line(float x1, float y1, float x2, float y2, Color c, float alpha = 1, float width = 1);
    void disc(float x, float y, float radius, Color c, float alpha = 1);
    void ring(float x, float y, float radius, Color c, float alpha = 1, float width = 1);
    void arc(float x, float y, float radius, float fromDegrees, float toDegrees, Color c, float alpha, float width);
    void glow(float x, float y, float radius, Color c, float alpha);  // soft light
    // A soft band of light around a circle, like an atmosphere.
    void halo(float x, float y, float radius, float thickness, Color c, float alpha);
    void text(const Box& b, const std::string& utf8, const Style& style);
    float textWidth(const std::string& utf8, const Style& style);

private:
    template <typename T>
    using Ptr = Microsoft::WRL::ComPtr<T>;
    ID2D1SolidColorBrush* brush(Color c, float alpha);
    IDWriteTextFormat* format(const Style& style);
    IDWriteTextLayout* layout(const std::string& utf8, const Style& style, float width, float height);

    Ptr<ID2D1Factory> factory_;
    Ptr<IDWriteFactory> write_;
    Ptr<ID2D1StrokeStyle> round_;
    const wchar_t* mono_ = L"Consolas";
    ID2D1RenderTarget* target_ = nullptr;  // owned by the window
    Ptr<ID2D1SolidColorBrush> solid_;
    Ptr<ID2D1Bitmap> background_;
    // Things that look the same in every frame are kept, because making them is slow.
    std::map<Color, Ptr<ID2D1Bitmap>> glows_;
    std::map<std::tuple<Color, float, Color, float>, Ptr<ID2D1LinearGradientBrush>> gradients_;
    std::map<std::tuple<IDWriteTextFormat*, float, float, std::string>, Ptr<IDWriteTextLayout>> layouts_;
    std::map<std::tuple<int, int, bool, int, bool>, Ptr<IDWriteTextFormat>> formats_;
};
