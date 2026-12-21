// test/stubs — a minimal Arduino-esp32 (2.x / IDF 4.4-shaped) stub set
// used ONLY for host-side syntax checking of the device modules
// (test/syntax_check.sh). Never compiled into the firmware.
#pragma once
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <functional>
#include "freertos/FreeRTOS.h"

typedef uint32_t esp_err_t;
#define ESP_OK 0
#define ESP_ERROR_CHECK(x) do { (void)(x); } while (0)
#define IRAM_ATTR
#define WORD_ALIGNED_ATTR

inline unsigned long millis() { return 0; }
inline void delay(unsigned long) {}
inline long random(long a, long b) { return a; }
inline void configTime(int, int, const char*, const char* = nullptr) {}

struct SerialClass {
    void begin(unsigned long) {}
    operator bool() { return true; }
    void write(const uint8_t*, size_t) {}
};
extern SerialClass Serial;

struct EspNs {
    uint32_t getFreeHeap() { return 0; }
};
extern EspNs ESP;

#define WL_CONNECTED 3
#define WL_IDLE_STATUS 0
#define WL_NO_SSID_AVAIL 1
#define WL_CONNECT_FAILED 2
#define WL_DISCONNECTED 4
#define WIFI_STA 1

struct IPAddress {
    operator uint32_t() { return 0; }
};

struct WiFiClass {
    int status() { return WL_DISCONNECTED; }
    void begin(const char*, const char*) {}
    void disconnect(bool, bool) {}
    void mode(int) {}
    int RSSI() { return -60; }
    IPAddress localIP() { return IPAddress{}; }
};
extern WiFiClass WiFi;


struct Preferences {
    bool begin(const char*, bool) { return true; }
    void end() {}
    size_t getBytesLength(const char*) { return 0; }
    size_t getBytes(const char*, void*, size_t) { return 0; }
    size_t putBytes(const char*, const void*, size_t) { return 1; }
    uint32_t getULong(const char*, uint32_t d) { return d; }
    size_t putULong(const char*, uint32_t) { return 1; }
    bool isKey(const char*) { return false; }
};

struct WiFiClientSecure {
    void setInsecure() {}
    void setHandshakeTimeout(unsigned) {}
    void setTimeout(unsigned) {}
    bool connect(const char*, uint16_t) { return true; }
    int available() { return 0; }
    int read(uint8_t*, size_t) { return 0; }
    size_t write(const uint8_t*, size_t) { return 0; }
    bool connected() { return false; }
    void stop() {}
};
