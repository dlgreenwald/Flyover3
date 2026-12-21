#include "clock_esp.h"

#include <Arduino.h>
#include <time.h>

namespace dev {

ClockEsp& clock_esp() {
    static ClockEsp g;
    return g;
}

bool ClockEsp::sntp_valid() {
    time_t t = time(nullptr);
    return t > 1600000000;   // ~Sept 2020: a real clock, not a 1970 boot
}

double ClockEsp::mono() const { return (double)millis() / 1000.0; }

double ClockEsp::epoch() const {
    if (sntp_valid()) return (double)time(nullptr);
    return offset_ + mono();
}

void ClockEsp::set_epoch(double epoch_s) {
    // only when SNTP has not delivered yet; once it has, time() wins
    // and the offset is stale anyway
    if (!sntp_valid()) offset_ = epoch_s - mono();
}

}  // namespace dev
