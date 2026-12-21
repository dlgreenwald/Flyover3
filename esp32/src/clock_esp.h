// clock_esp.h — the IClock device impl: SNTP primary, HTTP-Date
// software offset fallback (the matrix2 lesson: a dead wall clock
// paced the quota pacer into 15-minute parks).
#pragma once

#include "core/common.h"

namespace dev {

class ClockEsp : public m3::IClock {
public:
    // IClock
    double epoch() const override;   // wall clock, seconds
    double mono() const override;    // monotonic, seconds

    // seed the software offset from an HTTP Date header (SNTP wins
    // once valid, so this is only the fallback)
    void set_epoch(double epoch_s);

    // true once time() reports a plausible post-2020 epoch (SNTP set)
    static bool sntp_valid();

private:
    double offset_ = 0;   // Date-header fallback: epoch at boot mono 0
};

ClockEsp& clock_esp();

}  // namespace dev
