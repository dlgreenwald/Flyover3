// snapshot.h — TRACK_DATA double buffer (SPEC §8.4/§12): the core-0
// pipeline writes the inactive buffer and swaps atomically; the link
// task copies the current one without blocking and without ever
// triggering network work.
#pragma once

#include "freertos/FreeRTOS.h"
#include "link.h"

namespace dev {

class Snapshot {
public:
    // Producer: fill the inactive buffer, then swap.
    void publish(const tl_track_data& d);
    // Consumer (link task): copy the current buffer out. Never blocks.
    void read(tl_track_data* out) const;

private:
    tl_track_data buf_[2]{};
    volatile int cur_ = 0;
    mutable portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
};

Snapshot& snapshot();

}  // namespace dev
