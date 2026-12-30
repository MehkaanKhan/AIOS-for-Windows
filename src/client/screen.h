// A grid of coloured characters. Drawing changes the grid; render() returns the terminal
// codes for the cells that changed since the last call, so the picture does not flicker.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

using Color = std::uint32_t;  // 0xRRGGBB

namespace theme {
constexpr Color kBack = 0x0B1020, kPanel = 0x111831, kLine = 0x2B3860;
constexpr Color kText = 0xDCE5F5, kDim = 0x7183A6;
constexpr Color kCyan = 0x22D3EE, kViolet = 0xA78BFA, kGreen = 0x34D399;
constexpr Color kAmber = 0xFBBF24, kRed = 0xF87171, kBlue = 0x60A5FA;
}  // namespace theme

// Blends two colours: part 0 gives a, part 1 gives b.
Color mix(Color a, Color b, double part);

struct Cell {
    char32_t ch = U' ';
    Color fore = theme::kText;
    Color back = theme::kBack;
    bool operator==(const Cell& o) const { return ch == o.ch && fore == o.fore && back == o.back; }
    bool operator!=(const Cell& o) const { return !(*this == o); }
};

struct Rect {
    int x = 0, y = 0, width = 0, height = 0;
};

class Screen {
public:
    void resize(int width, int height);  // also forces the next render to draw everything
    void clear();
    int width() const { return width_; }
    int height() const { return height_; }
    const Cell& at(int x, int y) const { return cells_[static_cast<std::size_t>(y) * width_ + x]; }

    // Writes UTF-8 text on the existing background. Text longer than maxWidth ends with "…".
    // Returns the column after the text.
    int text(int x, int y, const std::string& utf8, Color fore, int maxWidth = 10000);
    void put(int x, int y, char32_t ch, Color fore);
    void fill(const Rect& area, Color back);
    void box(const Rect& area, Color line, Color back);
    void panel(const Rect& area, const std::string& title, Color accent);
    void bar(int x, int y, int width, double percent, Color from, Color to);

    std::string render();

private:
    bool inside(int x, int y) const { return x >= 0 && y >= 0 && x < width_ && y < height_; }
    Cell& cell(int x, int y) { return cells_[static_cast<std::size_t>(y) * width_ + x]; }

    int width_ = 0, height_ = 0;
    std::vector<Cell> cells_;
    std::vector<Cell> shown_;  // what the terminal shows now; empty: unknown
};

// Decodes UTF-8. Characters that may take two columns become '?', so columns stay aligned.
std::u32string decodeUtf8(const std::string& text);
void appendUtf8(std::string& text, char32_t ch);
