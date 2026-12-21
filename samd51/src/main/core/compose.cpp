// compose.cpp — port of matrix/compose.py: the single source of
// display decisions, as a backend-agnostic draw list. Pure: no
// displayio, no network. When the display changes, change THIS file;
// the renderers must stay dumb.
#include "compose.h"

#include "layout.h"

namespace m2 {

namespace {

// line-2 geometry (matrix/layout.py constants)
constexpr int kOrigLabelX = 0;
constexpr int kOrigLabelY = 16;
constexpr int kDestLabelX = 46;
constexpr int kDestLabelY = 16;
constexpr int kHomeLabelX = 0;
constexpr int kHomeLabelY = 21;
constexpr int kRangeLabelY = 16;   // == kLine2Y
constexpr int kPlaneSize = 10;

void append_text(std::vector<DrawCmd>* out, const std::string& s, int x,
                 int y, RGB color) {
    DrawCmd c;
    c.kind = DrawCmd::Kind::Text;
    snprintf(c.text, sizeof(c.text), "%s", s.c_str());
    c.x = x;
    c.y = y;
    c.color = color;
    out->push_back(c);
}

void append_line(std::vector<DrawCmd>* out, int x0, int y0, int x1, int y1,
                 RGB color) {
    DrawCmd c;
    c.kind = DrawCmd::Kind::Line;
    c.x0 = x0;
    c.y0 = y0;
    c.x1 = x1;
    c.y1 = y1;
    c.color = color;
    out->push_back(c);
}

void append_icon(std::vector<DrawCmd>* out, const IconSpec* spec, int x,
                 int y, RGB tint, bool has_tint) {
    DrawCmd c;
    c.kind = DrawCmd::Kind::Icon;
    c.icon = spec;
    c.icon_x = (uint8_t)x;
    c.icon_y = (uint8_t)y;
    c.tint = tint;
    c.has_tint = has_tint;
    out->push_back(c);
}

// the plane stamp rides the live pct/dist each call: the CP cached the
// rect on the state between polls (an allocation-churn fix); with
// std::string/vector there is no churn, so the rect is just computed.
void stamp_plane(std::vector<DrawCmd>* out, const Pt& center) {
    Rect r = plane_rect(center.x, center.y, kPlaneSize, kLine2Y, kHeight);
    append_icon(out, &icon_plane(), r.left, r.top, RGB{}, false);
}

}  // namespace

std::vector<DrawCmd>& arc_segments() {
    // the route-arc segments: constant geometry for a fixed kArc, so
    // the 12 lines are computed ONCE at first use (the Python module
    // did the same at import — the old per-frame rebuild was ~25k
    // small-pool allocations/hr of churn for zero variation).
    static std::vector<DrawCmd> segs = [] {
        std::vector<DrawCmd> v;
        v.reserve((size_t)kArcSteps);
        Pt prev = arc_point(0.0);
        for (int i = 1; i <= kArcSteps; ++i) {
            Pt p = arc_point(100.0 * i / kArcSteps);
            DrawCmd c;
            c.kind = DrawCmd::Kind::Line;
            c.x0 = (int)prev.x;
            c.y0 = (int)prev.y;
            c.x1 = (int)p.x;
            c.y1 = (int)p.y;
            c.color = kSky;
            v.push_back(c);
            prev = p;
        }
        return v;
    }();
    return segs;
}

void compose(const FlightState* state, int data_slot, double now,
             double backoff_until_s, int backoff_status,
             const char* backoff_label, std::vector<DrawCmd>* out) {
    out->clear();

    // the CP renderer's `state or {}`: a null state is the reserved
    // four-dash empty display (no crash, no icon)
    static const FlightState kEmpty{};
    const FlightState& s = state ? *state : kEmpty;

    // line 1: the airline slot, then the scrolling type
    const IconSpec* icon =
        airline_icon(str_of(s.mil[0] ? s.mil : s.code));
    if (icon) append_icon(out, icon, 0, 0, RGB{}, false);
    {
        std::string type = strip(s.type);
        DrawCmd c;
        c.kind = DrawCmd::Kind::Scroll;
        snprintf(c.text, sizeof(c.text), "%s",
                 type.empty() ? "----" : type.c_str());
        out->push_back(c);
    }

    if (backoff_until_s >= now) {
        // status + countdown on the bottom half, where the full 64px
        // width fits "HTTP 400" and "WAIT MM:SS" without truncation
        char buf[24];
        if (backoff_label && backoff_label[0])
            snprintf(buf, sizeof(buf), "%s", backoff_label);
        else if (backoff_status)
            snprintf(buf, sizeof(buf), "HTTP %d", backoff_status);
        else
            snprintf(buf, sizeof(buf), "HTTP ??");
        append_text(out, buf, 0, 16, kRed);
        int remaining = (int)(backoff_until_s - now);
        if (remaining < 0) remaining = 0;
        snprintf(buf, sizeof(buf), "WAIT %02d:%02d", remaining / 60,
                 remaining % 60);
        append_text(out, buf, 0, 24, kRed);
        return;  // frozen: no route section
    }

    // the cycling data readout (one metric per slot)
    if (s.data_n > 0)
        append_text(out, s.data_items[data_slot % s.data_n],
                    kTextX, 8, kFg);

    if (s.orig[0] && s.dest[0]) {
        // route section: [ORIG]/[DEST] labels over the arc
        append_text(out, s.orig, kOrigLabelX, kOrigLabelY, kGreen);
        append_text(out, s.dest, kDestLabelX, kDestLabelY, kRed);
        for (const DrawCmd& seg : arc_segments())
            out->push_back(seg);
        stamp_plane(out, arc_point(s.pct));
    } else {
        // no-route section: home icon + the rising range line
        append_icon(out, &icon_home(), kHomeLabelX, kHomeLabelY, kGreen,
                    true);
        double frac = NaN;
        if (isnum(s.dist) && isnum(s.range) && s.range != 0.0) {
            frac = s.dist / s.range;
            if (frac < 0.0) frac = 0.0;
            if (frac > 1.0) frac = 1.0;
        }
        double range = isnum(s.range) ? s.range : 0.0;
        Pt start = range_line_point(0.0, range);   // full length: plane rides it
        Pt end = range_line_point(1.0, range);
        append_line(out, (int)start.x, (int)start.y, (int)end.x, (int)end.y,
                    kSky);
        // the plane stamps BEFORE the label: at frac == 1 the plane's
        // icon reaches the label's cells, and painted on top it erased
        // the range value (paid on hardware 2026-12-21)
        stamp_plane(out, range_line_point(isnum(frac) ? frac : 0.0, range));
        char buf[24];
        snprintf(buf, sizeof(buf), "%.0f", range);
        append_text(out, buf, range_label_x(range), kRangeLabelY, kRed);
    }
}

}  // namespace m2
