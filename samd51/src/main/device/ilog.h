// ilog.h — the non-blocking serial logger.
//
// Adafruit_USBD_CDC::write() spins on yield() while the host holds
// DTR and nobody drains the TX FIFO (observed: the app's prints
// blocked forever with the port closed-but-asserted, the watchdog
// fired, and the device reset-looped). Log writes at most what the
// FIFO accepts and DROPS the rest — the app never blocks on serial,
// headless or not. Use Log.* everywhere Serial.* was used.
#pragma once

#include <Arduino.h>
#ifdef USE_TINYUSB
#include <Adafruit_TinyUSB.h>    // CDC stack of the main app env
#endif
#include <cstdarg>
#include <cstring>
#include <string>

namespace m2 {

struct LogTy {
    size_t write(const char* s, size_t n) {
        if (!Serial) return 0;
        int avail = Serial.availableForWrite();
        if (avail <= 0) return 0;      // FIFO full: drop, never block
        size_t take = (size_t)avail < n ? (size_t)avail : n;
        Serial.write((const uint8_t*)s, take);
        Serial.flush();   // inline submit: reaches the host even when
                          // the caller spins in setup (no loop running)
        return take;
    }
    void print(const char* s) { write(s, strlen(s)); }
    void print(const std::string& s) { write(s.c_str(), s.size()); }
    void print(int v) {
        char b[16];
        snprintf(b, sizeof(b), "%d", v);
        print(b);
    }
    void print(unsigned long v) {
        char b[24];
        snprintf(b, sizeof(b), "%lu", v);
        print(b);
    }
    void print(double v, int decimals = 2) {
        char b[40];
        snprintf(b, sizeof(b), "%.*f", decimals, v);
        print(b);
    }
    void println(const char* s) {
        print(s);
        write("\r\n", 2);
    }
    void println(const std::string& s) {
        print(s);
        write("\r\n", 2);
    }
    void println(int v) {
        print(v);
        write("\r\n", 2);
    }
    void println(unsigned long v) {
        print(v);
        write("\r\n", 2);
    }
    void printf(const char* fmt, ...) {
        char b[256];
        va_list args;
        va_start(args, fmt);
        int n = vsnprintf(b, sizeof(b), fmt, args);
        va_end(args);
        if (n > 0)
            write(b, (size_t)n < sizeof(b) ? (size_t)n : sizeof(b) - 1);
    }
    void flush() {
        if (!Serial) return;
        Serial.flush();   // non-blocking: submits the FIFO to the host
    }
};

// one stateless instance per TU — call sites use Log.printf(...)
static LogTy Log;

}  // namespace m2
