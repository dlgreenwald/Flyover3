// linkdev.h — the SPI device half of the link master (SPEC §11).
//
// link_xfer() is the ONLY function that touches the SPI peripheral and
// contains the ONLY waits in the firmware: READY-high (50 ms, 1000 ms
// while a log dump drains), the transfer, READY-low (2 ms) — all
// bounded, never looping. The EN pulse is a timed OUTPUT change over
// several loop passes (never a delay-wait).
#pragma once
#include <stdint.h>

namespace tlm {

// Link wiring (§2): CS 33, READY 31 (input, pulldown), ESP EN 30,
// ESP GPIO0 strap 29. SPI = SERCOM3 at SCK 34 / MISO 35 / MOSI 36
// (the variant's default SPI pins).
constexpr uint8_t kPinLinkCS = 33;
constexpr uint8_t kPinLinkReady = 31;
constexpr uint8_t kPinEspEn = 30;
constexpr uint8_t kPinEspGpio0 = 29;

constexpr uint32_t kSpiHz = 8000000;

class LinkDev {
public:
    bool begin();       // pin modes + SPI.begin
    void end();         // bridge entry: CS deasserted, SPI released
    bool rebegin();     // bridge exit: SPI back

    // One full-duplex 4128-byte transaction. Returns false on the
    // READY-high timeout (the only timeout path; never loops).
    bool xfer(const uint8_t* tx, uint8_t* rx, bool ready_1000);

    // Non-blocking EN pulse: start it, then call step() per pass until
    // it returns false (~100 ms low, then released).
    void pulse_en_start();
    bool pulse_en_step();   // true while the pulse is still running

    static void gpio0(bool low);       // strap control (bridge / normal)
    static void gpio0_input();         // strap released after the reset pulse

private:
    bool en_low_ = false;
    uint32_t en_at_ms_ = 0;
};

}  // namespace tlm
