// test/test_ladder.cpp — the §11 failure ladder state machine.
#include "test_util.h"

#include "core/ladder.h"

using namespace tlm;

int main() {
    // 12 failed polls -> one EN pulse
    Ladder l;
    for (int i = 0; i < 12; ++i) l.on_fail(1000 + i);
    CHECK(l.action(1100) == LadderAction::PulseEN);
    l.on_en_pulsed(1100);
    CHECK(l.action(1100) == LadderAction::None);

    // a success clears the streaks; the pulse is once per 30 s
    l.on_success();
    CHECK(l.failed_polls() == 0);
    CHECK(l.en_pulses() == 0);
    for (int i = 0; i < 11; ++i) l.on_fail(2000 + i);
    CHECK(l.action(2000) == LadderAction::None);   // 11 fails, and the
    l.on_fail(2011);                              // 30 s window is shut
    CHECK(l.action(33000) == LadderAction::PulseEN);
    l.on_en_pulsed(33000);

    // 5 EN attempts with no success between -> chip reset. The peer
    // never answered, so the cooldown is the 120 s spacing; each check
    // sits >120 s after the previous pulse (rounds 0-3 pulse, the 5th
    // attempt becomes the board reset).
    Ladder l2;
    for (int round = 0; round < 5; ++round) {
        uint32_t act_at = (round + 1) * 130000u;
        for (int i = 0; i < 12; ++i) l2.on_fail(act_at + i);
        if (round == 4)
            CHECK(l2.action(act_at) == LadderAction::ChipReset);
        else {
            CHECK(l2.action(act_at) == LadderAction::PulseEN);
            l2.on_en_pulsed(act_at);
        }
    }

    // never answered since boot: 120 s spacing (not 30 s)
    Ladder l3;
    for (int i = 0; i < 12; ++i) l3.on_fail(1000 + i);
    CHECK(l3.action(1100) == LadderAction::PulseEN);   // first is due
    l3.on_en_pulsed(1100);
    for (int i = 0; i < 12; ++i) l3.on_fail(2000 + i);
    CHECK(l3.action(33000) == LadderAction::None);      // 30 s: no
    CHECK(l3.action(123000) == LadderAction::PulseEN);  // 120 s: yes

    // but one success flips the cooldown back to 30 s
    l3.on_success();
    CHECK(l3.ever_ok());
    l3.on_en_pulsed(124000);
    for (int i = 0; i < 12; ++i) l3.on_fail(130000 + i);
    CHECK(l3.action(140000) == LadderAction::None);     // 16 s: shut
    CHECK(l3.action(155000) == LadderAction::PulseEN);  // 31 s: open

    return report("test_ladder");
}
