// socket_esp.h — ISocket over WiFiClientSecure. ONE TLS connection at
// a time is enforced by construction: the fetch pipeline is a single
// task and the only user of this socket, and HttpClient::start() stops
// the previous session before opening a new one.
//
// TLS by hostname (SNI is what WiFiClientSecure does natively when
// connect(host, port) is given the hostname). Cert verification: the
// api.adsb.lol / adsbdb / hexdb endpoints are public read-only data;
// the body is not a secret and the only credential (the adsb.lol key)
// rides the TLS channel — matrix2's NINA firmware used its own trust
// store with the same posture. setInsecure() is a deliberate choice,
// documented here: no pinned CA to expire on a 4 MB image.
#pragma once

#include <WiFiClientSecure.h>

#include "core/common.h"

namespace dev {

class EspSocket : public m3::ISocket {
public:
    bool connect_tls(const char* host, uint16_t port) override;
    int available() override;
    int read(uint8_t* out, int n) override;
    int write(const uint8_t* data, int n) override;
    bool connected() override;
    void stop() override;

    // Pet-the-watchdog hook (HttpClient's connect-establishment can
    // outlast the task-WDT window); main installs it at boot.
    static void set_heartbeat(void (*fn)(void));

private:
    WiFiClientSecure client_;
    void beat();
};

}  // namespace dev
