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
    // The line-1 type marquee renders at the renderer's own scroll
    // offset (scroll_step advances it; every render — 5s compose cycle,
    // status page, bar — uses the current offset, so the marquee never
    // snaps back mid-scroll).
    void render(const std::vector<DrawCmd>& cmds);

    // The line-1 type marquee: a new label restarts the scroll.
    void set_scroll_text(const std::string& text);
    // Advance the marquee one pixel and re-render the last frame
    // (the caller paces this at the animation frame rate).
    void scroll_step();

    // Debug: fill the 20px countdown bar with frac in [0, 1].
    void bar(double frac);
    void set_show_bar(bool on) { show_bar_ = on; }

    // matrix3: a TRACK_DATA seq change resets the animation key (§18
    // dwell rule — the target changed, the marquee restarts).
    void reset_scroll() { scroll_px_ = 0; }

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
    int scroll_px_ = 0;
    double last_bar_frac_ = -1.0;
    std::vector<DrawCmd> last_cmds_;   // re-rendered by scroll_step()
};

}  // namespace m2
