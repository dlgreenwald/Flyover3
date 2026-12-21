// ladder.h — the M4's ESP recovery ladder (SPEC §11), pure logic.
//
// The device shell executes the returned actions; the timing/state
// machine itself is pure so the host tests can drive it.
//
//   12 failed polls (~5-7 s)   -> pulse ESP EN, at most once/30 s
//   5 ESP resets with no       -> NVIC_SystemReset()
//   success between
//   never answered since boot  -> EN pulse at most every 120 s
//   hardware watchdog ~16 s    -> chip reset (device layer)
#pragma once
#include <stdint.h>

namespace tlm {

enum class LadderAction : uint8_t { None, PulseEN, ChipReset };

class Ladder {
public:
    struct Config {
        uint32_t fail_pulses = 12;        // failed polls per EN attempt
        uint32_t max_en_pulses = 5;       // EN attempts without success
        uint32_t en_cooldown_s = 30;      // normal EN pulse spacing
        uint32_t never_ok_cooldown_s = 120;  // never-answered spacing
    };

    explicit Ladder() {}
    explicit Ladder(const Config& cfg) : cfg_(cfg) {}

    // A valid framed response arrived: the ESP is alive.
    void on_success();
    // A poll produced no valid response.
    void on_fail(uint32_t now_ms);
    // The EN pulse was executed by the shell.
    void on_en_pulsed(uint32_t now_ms);

    // What the shell must do now (None usually).
    LadderAction action(uint32_t now_ms) const;

    bool ever_ok() const { return ever_ok_; }
    uint32_t failed_polls() const { return failed_polls_; }
    uint32_t en_pulses() const { return en_pulses_; }

private:
    Config cfg_{};
    bool ever_ok_ = false;
    uint32_t failed_polls_ = 0;
    uint32_t en_pulses_ = 0;
    uint32_t last_fail_ms_ = 0;
    uint32_t last_en_ms_ = 0;
    bool pending_pulse_ = false;
    bool pending_reset_ = false;
};

}  // namespace tlm
