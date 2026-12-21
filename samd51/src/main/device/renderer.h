// renderer.h — the Protomatter renderer (device only).
//
// Counterpart of matrix/render.py. The CP renderer mutated persistent
// displayio slots to avoid allocation; on the C++ side the framebuffer
// is ours — a full-frame redraw per frame (clear + compose draw list +
// matrix.show()) is <1ms of CPU and needs no persistent-slot state.
// Protomatter keeps the CP brightness decision: bit_depth 3.
#pragma once

#include <vector>

#include "../core/common.h"
#include "../core/compose.h"

namespace m2 {

class Renderer {
public:
    // Inits the HUB75 (64x32, bit_depth 3) and the draw budget. Returns
    // false when the matrix init failed (caller prints and resets).
    bool begin(bool show_bar);

    // One frame from the compose draw list. Full redraw, then show().
    void render(const std::vector<DrawCmd>& cmds, int scroll_index);

    // The cycling type page: a new type re-packs word frames (page 0
    // shown now); tick advances one full-width page every 5s.
    void set_scroll_text(const std::string& text);
    bool tick(double now_s);

    // Debug: fill the 20px countdown bar with frac in [0, 1].
    void bar(double frac);
    void set_show_bar(bool on) { show_bar_ = on; }

    // matrix3: a TRACK_DATA seq change resets the animation key (§18
    // dwell rule — the target changed, the pages restart).
    void reset_pages() { page_index_ = 0; next_page_at_ = 0.0; }

    // Boot trace: a short stage code on the cleared panel (used by
    // setup + drive_begin; the first live render replaces it).
    void stage(const char* code);

private:
    void clear_frame();
    void draw_icon(const IconSpec& spec, int x, int y, const RGB* tint);
    void draw_text(int x, int y, const std::string& text, RGB color);
    void draw_line(int x0, int y0, int x1, int y1, RGB color);

    bool show_bar_ = false;
    std::string scroll_text_;
    std::vector<std::string> pages_;
    int page_index_ = 0;
    double next_page_at_ = 0.0;
};

}  // namespace m2
