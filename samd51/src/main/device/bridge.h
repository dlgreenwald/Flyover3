// bridge.h — the ESP ROM loader USB bridge (SPEC §14, D6).
//
// The running M4 app IS the flasher's bridge: it watches the USB CDC
// stream for the ROM loader's SYNC frame (the byte-exact sequential
// pattern, proven on this board by tronbyt-matrixportal-m4), straps the
// ESP into download mode (GPIO0 low + reset pulse + GPIO0 back to
// INPUT), then runs the forwarding loop. The loop is the upstream
// never-returns design: it forwards both directions, follows the host
// baud, and exits by resetting BOTH chips after the proven idle rules —
// 10 s with no loader answer, 30 s of loader silence (a silent erase),
// or 30 s of host silence after the port closed (the DTR rule's slow
// form; the host must stay at 115200 unless the loader is asked to
// change baud, which the SLIP parser follows). The watchdog and
// TinyUSB/drive_task keep running throughout.
//
// Environment-agnostic: the CDC endpoints are injected as callbacks so
// the same code serves the main app (dtr-gated, budgeted) and the
// passthrough recovery build (raw).
#pragma once
#include <string.h>
#include <stdint.h>

namespace tlm {

struct BridgeIo {
    // USB CDC -> app: up to cap bytes, 0 = none pending
    int (*cdc_read)(uint8_t* buf, int cap);
    // app -> USB CDC: bytes written (0 = dropped, never retried)
    int (*cdc_write)(const uint8_t* buf, int n);
};

class Bridge {
public:
    explicit Bridge(const BridgeIo& io) : io_(io) {}

    // Per pass: scans the CDC stream for the SYNC frame and returns
    // true the moment the bridge must take over (the caller stops
    // normal operation and drives task() from then on).
    bool check_trigger();

    // Enter the bridge: drop the SPI link, GPIO0 low, EN pulse.
    // `enter_hw` is injected (device-specific: SPI release + EN).
    void enter(void (*enter_hw)(void*), void* ctx);

    // Runs the forwarding loop (see the header comment): forwards both
    // directions and exits by resetting both chips. Does not return in
    // practice; the return is only for the (unreached) exit path.
    bool task(uint32_t now_ms);

    bool active() const { return active_; }

    // SLIP frame-tracking state (the free-function feed in bridge.cpp
    // needs it, so it lives in the public section).
    struct Slip {
        bool in_frame = false;
        uint8_t dir = 0, cmd = 0;
        int idx = 0;
        uint32_t data_word = 0;
        void reset() { *this = Slip(); }
    };

private:
    void slip_feed_host(uint8_t b);
    void apply_baud(uint32_t baud);

    BridgeIo io_;
    bool active_ = false;

    // change-baudrate following: esptool syncs at 115200, then
    // switches to the requested baud mid-session
    bool baud_pending_ = false;
    uint32_t baud_new_ = 0;

    Slip host_slip_;   // CDC -> ESP frames (requests)
    Slip esp_slip_;    // ESP -> CDC frames (responses)
    int sync_matched_ = 0;
};

}  // namespace tlm
