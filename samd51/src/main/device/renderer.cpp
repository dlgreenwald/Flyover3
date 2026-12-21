// renderer.cpp — Protomatter renderer for the 64x32 HUB75 panel.
//
// Visual semantics ported from matrix/render.py + the host emulator
// (matrix/emulator.py), which is the shared 5x7 reference: full-frame
// redraw in compose-cmd order (arc lines then the plane stamp, so the
// occlusion matches displayio's), 5x7 glyphs in 6px advance, scroll
// text top at y=0 and the data readout at y=8 (the emulator's two-line
// split of the 48px window).
#include "renderer.h"

#include <Adafruit_GFX.h>
#include <Adafruit_Protomatter.h>
#include <Arduino.h>

#include "../core/compose.h"
#include "../core/font5x7.h"
#include "../core/icons.h"
#include "../core/layout.h"

namespace m2 {

namespace {

// MatrixPortal M4 HUB75 pinout — the WORKING parameters verified on
// this device (the etickt reference + hello build): bit_depth 4,
// FOUR address lines (A-D; the panel is 1/16-scan), double-buffered.
// PLAIN RAM ARRAYS: Protomatter's arch code mutates the pin arrays
// in place — constexpr (flash-resident) arrays hard-fault there.
static uint8_t kRgbPins[] = {7, 8, 9, 10, 11, 12};
static uint8_t kAddrPins[] = {17, 18, 19, 20};
static uint8_t kClockPin = 14;
static uint8_t kLatchPin = 15;
static uint8_t kOePin = 16;

Adafruit_Protomatter* g_matrix = nullptr;

uint16_t rgb565(RGB c) {
    return ((c.r >> 3) << 11) | ((c.g >> 2) << 5) | (c.b >> 3);
}

constexpr RGB kBarColor{168, 168, 168};   // 0xA8A8A8
constexpr int kScrollGap = 12;            // blank px between marquee loops

// icon-art chars map to palette slots: '.'=slot 0 (background, never
// drawn), '*'=slot 1, '#'=slot 2, 'A'..'Z'->3.. — the CP render's
// positional convention (chars index into ".*#" + alphabet, then
// max(1, min(idx, palette_n-1)) when painting)
size_t icon_char_index(char c) {
    switch (c) {
        case '*': return 1;
        case '#': return 2;
        default: return 3 + (c - 'A');   // 'A'..'Z' -> 3..28
    }
}

void draw_icon_spec(const IconSpec& spec, int ox, int oy, const RGB* tint) {
    for (int y = 0; y < spec.h; ++y) {
        for (int x = 0; x < spec.w; ++x) {
            char ch = spec.rows[y * spec.w + x];
            if (ch == '.') continue;
            size_t idx = icon_char_index(ch);
            // max(1, min(idx, palette_n-1)): slot 0 is the black
            // background; a 2-slot spec paints '*' white (or the tint)
            if (idx >= spec.palette_n) idx = spec.palette_n - 1;
            if (idx < 1) idx = 1;
            RGB c = spec.palette[idx];
            if (tint && spec.palette_n == 2) c = *tint;
            g_matrix->drawPixel(ox + x, oy + y, rgb565(c));
        }
    }
}

void draw_text_at(int x, int y, const std::string& text, RGB color,
                  int clip_x = 0) {
    uint16_t col = rgb565(color);
    for (size_t i = 0; i < text.size(); ++i) {
        // the emulator upper-cases all text first (the font has no
        // lowercase glyphs — they would draw as blanks otherwise)
        char ch = text[i];
        if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
        uint8_t rows[7];
        font5x7_glyph((uint8_t)ch, rows);
        for (int gy = 0; gy < 7; ++gy) {
            for (int gx = 0; gx < 5; ++gx) {
                if (rows[gy] & (1 << gx)) {
                    int px = x + (int)i * kCharW + gx;
                    if (px >= clip_x && px < kWidth && y + gy >= 0 &&
                        y + gy < kHeight)
                        g_matrix->drawPixel(px, y + gy, col);
                }
            }
        }
    }
}

void draw_line_at(int x0, int y0, int x1, int y1, RGB color) {
    uint16_t col = rgb565(color);
    int dx = abs(x1 - x0), dy = -abs(y1 - y0);
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy, x = x0, y = y0;
    while (true) {
        if (x >= 0 && x < kWidth && y >= 0 && y < kHeight)
            g_matrix->drawPixel(x, y, col);
        if (x == x1 && y == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y += sy;
        }
    }
}

}  // namespace

bool Renderer::begin(bool show_bar) {
    show_bar_ = show_bar;
    static Adafruit_Protomatter matrix(
        kWidth, 4 /*bit depth: the verified-working config*/,
        1, kRgbPins, 4,
        kAddrPins, kClockPin, kLatchPin, kOePin,
        true);
    g_matrix = &matrix;
    ProtomatterStatus st = matrix.begin();
    if (st != PROTOMATTER_OK) {
        Serial.printf("renderer: Protomatter.begin status=%d\n",
                      (int)st);
        return false;
    }
    return true;
}

void Renderer::clear_frame() {
    g_matrix->fillScreen(0);
}

void Renderer::draw_icon(const IconSpec& spec, int x, int y,
                         const RGB* tint) {
    draw_icon_spec(spec, x, y, tint);
}

void Renderer::draw_text(int x, int y, const std::string& text, RGB color) {
    draw_text_at(x, y, text, color);
}

void Renderer::draw_line(int x0, int y0, int x1, int y1, RGB color) {
    draw_line_at(x0, y0, x1, y1, color);
}

void Renderer::render(const std::vector<DrawCmd>& cmds) {
    clear_frame();
    for (const DrawCmd& c : cmds) {
        switch (c.kind) {
            case DrawCmd::Kind::Icon:
                if (c.icon)
                    draw_icon_spec(*c.icon, c.icon_x, c.icon_y,
                                   c.has_tint ? &c.tint : nullptr);
                break;
            case DrawCmd::Kind::Scroll: {
                // the emulator's placement: type text top at y=0.
                // A label wider than the text window pixel-scrolls
                // (the caller advances one px per frame); one that
                // fits stays put. Both marquee copies are clipped at
                // the icon slot (kTextX) so they never paint it.
                int label_w = (int)strlen(c.text) * kCharW;
                int visible = kWidth - kTextX;
                if (label_w <= visible) {
                    draw_text_at(kTextX, 0, c.text, kFg, kTextX);
                    break;
                }
                int loop = label_w + kScrollGap;
                int px = ((scroll_px_ % loop) + loop) % loop;
                draw_text_at(kTextX - px, 0, c.text, kFg, kTextX);
                draw_text_at(kTextX - px + loop, 0, c.text, kFg, kTextX);
                break;
            }
            case DrawCmd::Kind::Text:
                draw_text_at(c.x, c.y, c.text, c.color);
                break;
            case DrawCmd::Kind::Line:
                // compose emits full-frame coords (the CP renderer
                // shifted into a band canvas at y=16; no band here)
                draw_line_at(c.x0, c.y0, c.x1, c.y1, c.color);
                break;
        }
    }
    // the DEBUG_BAR countdown rides every frame (bar() only stores
    // the fraction; the strip lives at the bottom-right corner)
    if (show_bar_ && last_bar_frac_ >= 0.0) {
        int filled = (int)(last_bar_frac_ * 20 + 0.5);
        if (filled < 0) filled = 0;
        if (filled > 20) filled = 20;
        for (int x = 0; x < 20; ++x)
            g_matrix->drawPixel(44 + x, 31,
                                x < filled ? rgb565(kBarColor) : 0);
    }
    g_matrix->show();
    last_cmds_ = cmds;
}

void Renderer::set_scroll_text(const std::string& text) {
    if (scroll_text_ == text) return;
    scroll_text_ = text;
    scroll_px_ = 0;   // new label: the marquee restarts
}

void Renderer::scroll_step() {
    if (last_cmds_.empty()) return;
    int label_w = (int)strlen(scroll_text_.c_str()) * kCharW;
    int visible = kWidth - kTextX;
    if (label_w <= visible) return;   // fits: nothing to scroll
    ++scroll_px_;
    render(last_cmds_);
}

void Renderer::bar(double frac) {
    if (!show_bar_) return;
    last_bar_frac_ = frac;   // render() paints the strip every frame
    if (!last_cmds_.empty()) render(last_cmds_);
}

void Renderer::stage(const char* code) {
    if (!g_matrix) return;
    clear_frame();
    draw_text_at(0, 4, code, kFg);
    g_matrix->show();
}

}  // namespace m2
