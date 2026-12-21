// log_ring.h — the ESP logging transport (SPEC §13): an
// esp_log_set_vprintf() hook that only formats into a stack buffer and
// copies into a spinlocked drop-oldest ring; a low-priority pump task
// drains it to UART0; LOG_GET serves records from the ring (tag ≤ 24 /
// msg ≤ 160, truncate-not-drop, monotonic seq, dropped_total).
#pragma once

#include <stdarg.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "link.h"

namespace dev {

class LogRing {
public:
    static constexpr int kSlots = 24;   // 24 × 193 B ≈ 4.6 KB

    // Install the vprintf hook. Call once at boot.
    void install();

    // Hook entry (public for tests on the host side).
    int vprintf_hook(const char* fmt, va_list ap);

    // LOG_GET query: records with seq > since_seq and level >= level_min,
    // oldest-first, up to max_records. Returns the count written.
    // next_seq/dropped/always the live counters; *more_pending set when
    // matching records remain beyond this batch.
    int query(uint16_t since_seq, uint8_t level_min, uint8_t max_records,
              tl_log_rec* out, int out_n, uint16_t* next_seq,
              uint16_t* dropped_total, bool* more_pending);

    // Records waiting with seq > since_seq (STATUS.log_pending).
    int pending(uint16_t since_seq);

    // Drain cursor for the UART pump: the oldest record with seq >
    // *cursor, or false when drained. Advances nothing (caller commits
    // with commit_uart(*cursor) after a successful write).
    bool next_for_uart(uint16_t* cursor, tl_log_rec* out);
    void commit_uart(uint16_t cursor);

    // live counters (STATUS.log_next_seq / log_dropped)
    void counters(uint16_t* next_seq, uint16_t* dropped);

private:
    void push(uint8_t level, uint32_t ts_ms, const char* tag, const char* msg);

    uint8_t slots_[kSlots][sizeof(tl_log_rec)];
    mutable portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
    int head_ = 0;              // index of the oldest record, or -1
    int count_ = 0;
    uint16_t next_seq_ = 1;     // next seq to hand out (wraps)
    uint16_t dropped_ = 0;      // records lost since boot
    uint16_t uart_cursor_ = 0;
};

LogRing& log_ring();

// The pump task (low priority, core 0): drains the ring to UART0.
void start_log_pump();

}  // namespace dev
