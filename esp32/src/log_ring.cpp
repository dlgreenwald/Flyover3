// log_ring.cpp — see log_ring.h. No I/O inside the vprintf hook: it
// formats into a stack buffer, parses the standard IDF log line and
// copies into the ring under a spinlock. Records are truncated at the
// caps (never dropped for being long); the ring is drop-oldest with a
// dropped counter.
#include "log_ring.h"

#include <cstdio>
#include <cstring>

#include "Arduino.h"
#include "esp_log.h"
#include "freertos/task.h"

namespace dev {

namespace {

constexpr uint8_t kLevelE = 0, kLevelW = 1, kLevelI = 2, kLevelD = 3,
                  kLevelV = 4;

int level_of(char c) {
    switch (c) {
        case 'E': return kLevelE;
        case 'W': return kLevelW;
        case 'I': return kLevelI;
        case 'D': return kLevelD;
        case 'V': return kLevelV;
        default: return -1;
    }
}

// Strip ANSI CSI sequences (IDF color codes) in place. Returns the
// new length.
size_t strip_ansi(char* s, size_t n) {
    size_t w = 0;
    for (size_t i = 0; i < n;) {
        if (s[i] == 0x1B) {
            // ESC [ ... letter, or ESC + anything (best effort)
            if (i + 1 < n && s[i + 1] == '[') {
                i += 2;
                while (i < n && !((s[i] >= '@') && (s[i] <= '~'))) ++i;
                if (i < n) ++i;    // the terminating letter
                continue;
            }
            i += 2;
            continue;
        }
        s[w++] = s[i++];
    }
    return w;
}

static int hook_trampoline(const char* fmt, va_list ap) {
    return log_ring().vprintf_hook(fmt, ap);
}

}  // namespace

void LogRing::install() {
    esp_log_set_vprintf(&hook_trampoline);
}

LogRing& log_ring() {
    static LogRing g;
    return g;
}

void LogRing::push(uint8_t level, uint32_t ts_ms, const char* tag,
                   const char* msg) {
    tl_log_rec r{};
    r.seq = next_seq_;
    r.ts_ms = ts_ms;
    r.level = level;
    size_t tn = strlen(tag);
    if (tn > TL_LOG_TAG_MAX) tn = TL_LOG_TAG_MAX;   // truncate, not drop
    size_t mn = strlen(msg);
    if (mn > TL_LOG_MSG_MAX) mn = TL_LOG_MSG_MAX;
    r.tag_len = (uint8_t)tn;
    r.msg_len = (uint8_t)mn;
    if (tn) memcpy(r.tag, tag, tn);
    if (mn) memcpy(r.msg, msg, mn);

    portENTER_CRITICAL(&mux_);
    if (count_ == kSlots) {              // drop-oldest
        head_ = (head_ + 1) % kSlots;
        --count_;
        ++dropped_;
    }
    *reinterpret_cast<tl_log_rec*>(slots_[(head_ + count_) % kSlots]) = r;
    ++count_;
    ++next_seq_;                         // next_seq_ == 0 is legal (wraps)
    portEXIT_CRITICAL(&mux_);
}

int LogRing::vprintf_hook(const char* fmt, va_list ap) {
    char buf[256];
    int n = vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
    if (n < 0) return 0;
    if (n > (int)(sizeof(buf) - 1)) n = (int)(sizeof(buf) - 1);
    size_t len = strip_ansi(buf, (size_t)n);
    // drop the trailing newline (records carry no trailing '\n')
    while (len && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) --len;
    buf[len] = '\0';

    // Parse the standard IDF line: "L (ts) tag: msg". Anything that
    // does not match rides as level I, empty tag.
    uint8_t level = kLevelI;
    char tag[TL_LOG_TAG_MAX + 1] = "";
    const char* msg = buf;
    size_t p = 0;
    while (p < len && buf[p] == ' ') ++p;
    int lv = p < len ? level_of(buf[p]) : -1;
    if (lv >= 0 && p + 1 < len && buf[p + 1] == ' ') {
        level = (uint8_t)lv;
        ++p;
        while (p < len && buf[p] == ' ') ++p;
        if (p < len && buf[p] == '(') {
            while (p < len && buf[p] != ')') ++p;
            if (p < len) ++p;
            while (p < len && buf[p] == ' ') ++p;
            const char* colon = (const char*)memchr(buf + p, ':', len - p);
            if (colon) {
                size_t tn = (size_t)(colon - (buf + p));
                if (tn > TL_LOG_TAG_MAX) tn = TL_LOG_TAG_MAX;
                memcpy(tag, buf + p, tn);
                tag[tn] = '\0';
                msg = colon + 1;
                while (*msg == ' ') ++msg;
            }
        }
    }
    push(level, esp_log_timestamp(), tag, msg);
    return n;   // the caller's vprintf contract: bytes consumed
}

int LogRing::query(uint16_t since_seq, uint8_t level_min, uint8_t max_records,
                   tl_log_rec* out, int out_n, uint16_t* next_seq,
                   uint16_t* dropped_total, bool* more_pending) {
    if (out) out[0] = tl_log_rec{};   // (keep the compiler honest)
    int written = 0;
    bool more = false;
    portENTER_CRITICAL(&mux_);
    for (int i = 0; i < count_; ++i) {
        const tl_log_rec& r =
            *reinterpret_cast<const tl_log_rec*>(slots_[(head_ + i) % kSlots]);
        if ((int16_t)(r.seq - since_seq) <= 0) continue;   // not newer
        if (r.level < level_min) continue;
        if (written < out_n && written < max_records) {
            if (out) out[written] = r;
            ++written;
        } else {
            more = true;
            break;
        }
    }
    if (next_seq) *next_seq = next_seq_;
    if (dropped_total) *dropped_total = dropped_;
    if (more_pending) *more_pending = more;
    portEXIT_CRITICAL(&mux_);
    return written;
}

int LogRing::pending(uint16_t since_seq) {
    portENTER_CRITICAL(&mux_);
    int n = 0;
    for (int i = 0; i < count_; ++i) {
        const tl_log_rec& r =
            *reinterpret_cast<const tl_log_rec*>(slots_[(head_ + i) % kSlots]);
        if ((int16_t)(r.seq - since_seq) > 0) ++n;
    }
    portEXIT_CRITICAL(&mux_);
    return n;
}

bool LogRing::next_for_uart(uint16_t* cursor, tl_log_rec* out) {
    portENTER_CRITICAL(&mux_);
    bool found = false;
    for (int i = 0; i < count_; ++i) {
        const tl_log_rec& r =
            *reinterpret_cast<const tl_log_rec*>(slots_[(head_ + i) % kSlots]);
        if ((int16_t)(r.seq - uart_cursor_) > 0) {
            if (out) *out = r;
            if (cursor) *cursor = r.seq;
            found = true;
            break;
        }
    }
    portEXIT_CRITICAL(&mux_);
    return found;
}

void LogRing::commit_uart(uint16_t cursor) {
    portENTER_CRITICAL(&mux_);
    uart_cursor_ = cursor;
    portEXIT_CRITICAL(&mux_);
}

// ---- UART pump -------------------------------------------------------------

void pump_once() {
    tl_log_rec r;
    uint16_t seq;
    if (!log_ring().next_for_uart(&seq, &r)) return;
    // Arduino-core line shape "[ts][L][tag] msg\r\n" — the M4 relay's
    // uart_emit parses this shape (and trims ".cpp:NNN" tags, a no-op
    // for our IDF-style tags). Serial writes go to UART0 directly and
    // do NOT re-enter the vprintf hook.
    static const char kLevels[] = "EWIDV";
    char line[TL_LOG_TAG_MAX + TL_LOG_MSG_MAX + 32];
    int n = snprintf(line, sizeof(line), "[%lu][%c][%.*s] %.*s\r\n",
                     (unsigned long)r.ts_ms, kLevels[r.level % 5],
                     (int)r.tag_len, r.tag, (int)r.msg_len, r.msg);
    if (n > 0) {
        Serial.write((const uint8_t*)line, (size_t)n);
        log_ring().commit_uart(seq);
    }
}

void log_pump_task(void*) {
    for (;;) {
        pump_once();
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void start_log_pump() {
    xTaskCreatePinnedToCore(log_pump_task, "log_pump", 4096, nullptr,
                            2, nullptr, 0);
}

void LogRing::counters(uint16_t* next_seq, uint16_t* dropped) {
    portENTER_CRITICAL(&mux_);
    if (next_seq) *next_seq = next_seq_;
    if (dropped) *dropped = dropped_;
    portEXIT_CRITICAL(&mux_);
}

}  // namespace dev
