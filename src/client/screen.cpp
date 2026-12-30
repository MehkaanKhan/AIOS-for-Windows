#include "client/screen.h"

#include <algorithm>
#include <cmath>

Color mix(Color a, Color b, double part) {
    part = std::clamp(part, 0.0, 1.0);
    Color result = 0;
    for (int shift : {16, 8, 0}) {
        double from = (a >> shift) & 0xFF, to = (b >> shift) & 0xFF;
        result |= static_cast<Color>(std::lround(from + (to - from) * part)) << shift;
    }
    return result;
}

std::u32string decodeUtf8(const std::string& text) {
    std::u32string result;
    for (std::size_t i = 0; i < text.size();) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        int length = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        char32_t ch = length == 1 ? c : length == 2 ? c & 0x1F : length == 3 ? c & 0x0F : c & 0x07;
        bool valid = length > 0 && i + length <= text.size();
        for (int k = 1; valid && k < length; ++k) {
            unsigned char next = static_cast<unsigned char>(text[i + k]);
            valid = (next >> 6) == 2;
            ch = (ch << 6) | (next & 0x3F);
        }
        i += valid ? length : 1;
        bool control = ch < 32 || (ch >= 0x7F && ch < 0xA0);
        bool combining = ch >= 0x300 && ch < 0x370;
        bool wide = (ch >= 0x1100 && ch < 0x1200) || ch >= 0x2E80;
        if (ch == U'\t') result += U' ';
        else if (!valid || control || combining || wide) result += U'?';
        else result += ch;
    }
    return result;
}

void appendUtf8(std::string& text, char32_t ch) {
    auto add = [&](char32_t value) { text += static_cast<char>(value); };
    if (ch < 0x80) {
        add(ch);
    } else if (ch < 0x800) {
        add(0xC0 | (ch >> 6));
        add(0x80 | (ch & 0x3F));
    } else if (ch < 0x10000) {
        add(0xE0 | (ch >> 12));
        add(0x80 | ((ch >> 6) & 0x3F));
        add(0x80 | (ch & 0x3F));
    } else {
        add(0xF0 | (ch >> 18));
        add(0x80 | ((ch >> 12) & 0x3F));
        add(0x80 | ((ch >> 6) & 0x3F));
        add(0x80 | (ch & 0x3F));
    }
}

void Screen::resize(int width, int height) {
    width_ = std::max(width, 0);
    height_ = std::max(height, 0);
    cells_.assign(static_cast<std::size_t>(width_) * height_, Cell{});
    shown_.clear();
}

void Screen::clear() { std::fill(cells_.begin(), cells_.end(), Cell{}); }

void Screen::put(int x, int y, char32_t ch, Color fore) {
    if (!inside(x, y)) return;
    cell(x, y).ch = ch;
    cell(x, y).fore = fore;
}

int Screen::text(int x, int y, const std::string& utf8, Color fore, int maxWidth) {
    std::u32string chars = decodeUtf8(utf8);
    if (maxWidth <= 0) return x;
    if (static_cast<int>(chars.size()) > maxWidth) {
        chars.resize(static_cast<std::size_t>(maxWidth));
        chars.back() = U'\u2026';
    }
    for (char32_t ch : chars) put(x++, y, ch, fore);
    return x;
}

void Screen::fill(const Rect& r, Color back) {
    for (int y = r.y; y < r.y + r.height; ++y) {
        for (int x = r.x; x < r.x + r.width; ++x) {
            if (inside(x, y)) cell(x, y) = Cell{U' ', theme::kText, back};
        }
    }
}

void Screen::box(const Rect& r, Color line, Color back) {
    if (r.width < 2 || r.height < 2) return;
    fill(r, back);
    int right = r.x + r.width - 1, bottom = r.y + r.height - 1;
    for (int x = r.x + 1; x < right; ++x) {
        put(x, r.y, U'\u2500', line);
        put(x, bottom, U'\u2500', line);
    }
    for (int y = r.y + 1; y < bottom; ++y) {
        put(r.x, y, U'\u2502', line);
        put(right, y, U'\u2502', line);
    }
    put(r.x, r.y, U'\u256D', line);
    put(right, r.y, U'\u256E', line);
    put(r.x, bottom, U'\u2570', line);
    put(right, bottom, U'\u256F', line);
}

void Screen::panel(const Rect& r, const std::string& title, Color accent) {
    box(r, theme::kLine, theme::kPanel);
    text(r.x + 2, r.y, " " + title + " ", accent, r.width - 4);
}

void Screen::bar(int x, int y, int width, double percent, Color from, Color to) {
    double filled = std::clamp(percent, 0.0, 100.0) / 100 * width;
    for (int i = 0; i < width; ++i) {
        Color color = mix(from, to, width > 1 ? static_cast<double>(i) / (width - 1) : 0);
        double part = filled - i;
        if (part >= 0.75) put(x + i, y, U'\u2588', color);
        else if (part >= 0.25) put(x + i, y, U'\u258C', color);
        else put(x + i, y, U'\u2591', theme::kLine);
    }
}

std::string Screen::render() {
    std::string out;
    bool all = shown_.size() != cells_.size();
    if (all) shown_.assign(cells_.size(), Cell{});
    bool colored = false;
    Color fore = 0, back = 0;
    auto setColor = [&](int code, Color c) {
        out += "\x1b[" + std::to_string(code) + ";2;" + std::to_string((c >> 16) & 0xFF) + ";" +
               std::to_string((c >> 8) & 0xFF) + ";" + std::to_string(c & 0xFF) + "m";
    };
    for (int y = 0; y < height_; ++y) {
        int cursor = -1;  // column where the terminal will write next on this row
        for (int x = 0; x < width_; ++x) {
            std::size_t i = static_cast<std::size_t>(y) * width_ + x;
            const Cell& c = cells_[i];
            if (!all && c == shown_[i]) continue;
            if (cursor != x) out += "\x1b[" + std::to_string(y + 1) + ";" + std::to_string(x + 1) + "H";
            if (!colored || c.fore != fore) setColor(38, fore = c.fore);
            if (!colored || c.back != back) setColor(48, back = c.back);
            colored = true;
            appendUtf8(out, c.ch);
            cursor = x + 1;
            shown_[i] = c;
        }
    }
    return out;
}
