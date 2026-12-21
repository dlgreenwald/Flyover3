#include "snapshot.h"

#include "Arduino.h"

namespace dev {

static Snapshot g_snapshot;
Snapshot& snapshot() { return g_snapshot; }

void Snapshot::publish(const tl_track_data& d) {
    int nxt = cur_ ^ 1;
    buf_[nxt] = d;
    portENTER_CRITICAL(&mux_);
    cur_ = nxt;
    portEXIT_CRITICAL(&mux_);
}

void Snapshot::read(tl_track_data* out) const {
    if (!out) return;
    portENTER_CRITICAL(&mux_);
    *out = buf_[cur_];
    portEXIT_CRITICAL(&mux_);
}

}  // namespace dev
