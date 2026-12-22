// log_out.cpp — logging OUT of the ESP, two transports (SPEC §13).
#include "log_out.h"

#include <Arduino.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace tlm {

namespace {

// the per-pass CDC budget (§13: cap ~256 bytes/pass)
constexpr int kPassBudget = 256;
// the UART relay reads a small chunk per pass (never behind a long op)
constexpr int kUartChunk = 96;

int g_budget = kPassBudget;

// Gate: dtr checked first; zero-length write = drop, never retried.
// Returns bytes accepted (0 = dropped).
size_t cdc_write(const char* s, size_t n) {
    if (g_budget <= 0) return 0;
    if ((int)n > g_budget) n = (size_t)g_budget;
    if (!Serial.dtr()) return 0;       // port closed: drop, no retry
    size_t w = Serial.write((const uint8_t*)s, n);
    if (w == 0) return 0;              // FIFO did not take it: drop
    g_budget -= (int)w;
    return w;
}

void cdc_printf(const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    size_t take = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1;
    cdc_write(buf, take);
    // newline rides the same budget; a dropped newline is harmless
    if (take < (size_t)n) return;
    cdc_write("\r\n", 2);
}

// ---- UART relay line assembler ------------------------------------------
const char* kLevelChar = "EWIDV";
char g_line[300];
size_t g_line_n = 0;

// compact the arduino-core log shape "[  522171][I][fetcher.cpp:264] msg"
// into "I fetcher: msg" — a human-readable relay without the boilerplate
void uart_emit() {
    char out[300];
    size_t on = 0;
    auto put = [&](const char* s, size_t n) {
        if (on + n < sizeof(out)) { memcpy(out + on, s, n); on += n; }
    };
    // parse: '[' ws* digits ']' '[' level ']' '[' tag ']' ' ' rest
    const char* s = g_line;
    size_t n = g_line_n;
    size_t i = 0;
    bool matched = false;
    if (n > 0 && s[0] == '[') {
        size_t j = 1;
        while (j < n && s[j] != ']') ++j;          // timestamp/level frame
        if (j + 2 < n && s[j + 1] == '[' && j + 3 < n) {
            char lvl = s[j + 2];
            size_t k = j + 3;
            while (k < n && s[k] != ']') ++k;
            if (k + 2 < n && s[k + 1] == '[') {
                size_t t0 = k + 2, t1 = t0;
                while (t1 < n && s[t1] != ']') ++t1;
                if (t1 < n && t1 + 1 < n) {
                    const char* lvlp = strchr(kLevelChar, lvl);
                    char lc = lvlp ? lvl : '?';
                    // trim ".cpp:NNN" from the tag
                    const char* tag = s + t0;
                    size_t tag_n = t1 - t0;
                    char tagc[40];
                    size_t tn = tag_n < sizeof(tagc) ? tag_n : sizeof(tagc) - 1;
                    memcpy(tagc, tag, tn);
                    tagc[tn] = 0;
                    char* dot = strstr(tagc, ".cpp");
                    if (dot) *dot = 0;
                    put("[esp:uart] ", 11);
                    put(&lc, 1);
                    put(" ", 1);
                    put(tagc, strlen(tagc));
                    put(": ", 2);
                    put(s + t1 + 2, n - (t1 + 2));
                    matched = true;
                }
            }
        }
    }
    if (!matched) {
        put("[esp:uart] ", 11);
        put(g_line, g_line_n);
    }
    put("\r\n", 2);
    // known-noise drop: the arduino core logs EBADF on every
    // Connection: close (its teardown sets a socket option on fd 0,
    // which is already closed). The fetch layer classifies failures
    // itself; this line carries no signal. Two shapes: the ARDUHAL-era
    // text and the IDF-path text (USE_ESP_IDF_LOG tags the untagged
    // core TUs "ARDUINO" and drops the function prefix). (The
    // compile-time CORE_DEBUG_LEVEL gate makes esp_log_level_set
    // unable to suppress the WiFiClient tag.)
    if (on > 40 && (strstr(out, "setSocketOption(): fail on 0") ||
                    strstr(out, "fail on 0, errno")))
        return;
    cdc_write(out, (int)on);
}

}  // namespace

void log_out_begin() { Serial2.begin(115200); }

void log_out_pass_begin() { g_budget = kPassBudget; }

void uart_poll() {
    if (g_budget <= 0) return;
    uint8_t chunk[kUartChunk];
    int n = 0;
    while (n < kUartChunk && Serial2.available() > 0) {
        chunk[n++] = (uint8_t)Serial2.read();
    }
    bool dropping = false;   // a budget-cut line: skip to the next '\n'
    for (int i = 0; i < n; ++i) {
        char c = (char)chunk[i];
        if (c == '\n') {
            if (dropping) {
                dropping = false;   // the cut line ends here: discard it
                g_line_n = 0;
            } else if (g_line_n) {
                uart_emit();
                g_line_n = 0;
            }
            if (g_budget <= 0) return;  // drop the rest of the chunk
            continue;
        }
        if (c == '\r') continue;
        // the budget ran out mid-line: drop to the next newline rather
        // than splice the next record's bytes onto the truncated one
        if (g_budget <= 0) { dropping = true; continue; }
        if (g_line_n + 1 >= sizeof(g_line)) {
            uart_emit();  // overlong line: emit what assembled
            g_line_n = 0;
        }
        g_line[g_line_n++] = c;
        g_line[g_line_n] = 0;
    }
}

void link_log_rec(uint16_t seq, uint32_t ts_ms, uint8_t level,
                  const char* tag, uint8_t tag_len, const char* msg,
                  uint8_t msg_len) {
    char lvl = level < 5 ? kLevelChar[level] : '?';
    cdc_printf("[esp:link +%lu %c seq%u]", (unsigned long)ts_ms, lvl,
               (unsigned)seq);
    if (tag_len) cdc_write(" ", 1), cdc_write(tag, tag_len);
    if (msg_len) cdc_write(" ", 1), cdc_write(msg, msg_len);
    cdc_write("\r\n", 2);
}

void link_log_gap(uint16_t a, uint16_t b, uint16_t lost) {
    cdc_printf("[esp:link %u->%u: %u lines lost]", (unsigned)a,
               (unsigned)b, (unsigned)lost);
}

void link_banner(const tl_hello_resp& h) {
    char ver[25];
    memcpy(ver, h.fw_semver, 24);
    ver[24] = 0;
    size_t n = 0;
    while (n < 24 && ver[n] != 0) ++n;
    cdc_printf("adsb-tracker %.*s (%lu) proto %u.%u", (int)n, ver,
               (unsigned long)h.build_id, h.proto_major, h.proto_minor);
}

}  // namespace tlm
