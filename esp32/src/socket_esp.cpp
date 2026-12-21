#include "socket_esp.h"

#include "Arduino.h"

namespace dev {

namespace {
void (*g_heartbeat)(void) = nullptr;
}

void EspSocket::set_heartbeat(void (*fn)(void)) { g_heartbeat = fn; }

void EspSocket::beat() {
    if (g_heartbeat) g_heartbeat();
}

bool EspSocket::connect_tls(const char* host, uint16_t port) {
    if (!host) return false;
    // Free the TLS slot FIRST, then a settle beat, then open — the
    // exact order that establishes reliably (matrix2 burn-in lore).
    client_.stop();
    delay(300);
    beat();
    client_.setInsecure();          // see header note
    client_.setHandshakeTimeout(8); // one attempt stays inside the WDT
    client_.setTimeout(10);         // socket-level read guard (the 20 s
                                    // stall watchdog lives in the
                                    // HttpClient port)
    beat();
    bool ok = client_.connect(host, port);
    beat();
    if (!ok) client_.stop();
    return ok && client_.connected();
}

int EspSocket::available() { return client_.available(); }

int EspSocket::read(uint8_t* out, int n) {
    if (!out || n <= 0) return 0;
    int got = client_.read(out, n);
    return got > 0 ? got : 0;
}

int EspSocket::write(const uint8_t* data, int n) {
    if (!data || n <= 0) return 0;
    size_t got = client_.write(data, (size_t)n);
    // map the Arduino write to the ISocket contract: 0 = dead session
    // (whole-open retry), partial passes through (fail outright per
    // RFC 9112 §9.5), full = n
    if (got >= (size_t)n) return n;
    if (got > 0) return (int)got;
    return 0;
}

bool EspSocket::connected() { return client_.connected(); }

void EspSocket::stop() { client_.stop(); }

}  // namespace dev
