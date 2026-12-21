// ladder.cpp — the M4's ESP recovery ladder (SPEC §11), pure logic.
#include "ladder.h"

namespace tlm {

static bool elapsed(uint32_t now_ms, uint32_t since_ms, uint32_t span_s) {
    return (uint32_t)(now_ms - since_ms) >= span_s * 1000u;
}

void Ladder::on_success() {
    ever_ok_ = true;
    failed_polls_ = 0;
    // a success between EN pulses clears the pulse streak (the ladder
    // counts only resets with NO success between)
    en_pulses_ = 0;
    pending_reset_ = false;
}

void Ladder::on_fail(uint32_t now_ms) {
    ++failed_polls_;
    last_fail_ms_ = now_ms;
    if (failed_polls_ >= cfg_.fail_pulses) {
        // the 5th EN attempt with no success between gives up on the
        // ESP: the whole board resets (the watchdog's last resort)
        if (en_pulses_ + 1 >= cfg_.max_en_pulses) pending_reset_ = true;
    }
}

void Ladder::on_en_pulsed(uint32_t now_ms) {
    last_en_ms_ = now_ms;
    ++en_pulses_;
    failed_polls_ = 0;
}

LadderAction Ladder::action(uint32_t now_ms) const {
    if (pending_reset_) return LadderAction::ChipReset;
    if (failed_polls_ >= cfg_.fail_pulses) {
        // cooldown: at most one EN pulse per 30 s once the ESP has
        // ever answered; 120 s while it never answered since boot
        uint32_t cooldown =
            ever_ok_ ? cfg_.en_cooldown_s : cfg_.never_ok_cooldown_s;
        if (last_en_ms_ == 0 ||
            elapsed(now_ms, last_en_ms_, cooldown))
            return LadderAction::PulseEN;
    }
    return LadderAction::None;
}

}  // namespace tlm
