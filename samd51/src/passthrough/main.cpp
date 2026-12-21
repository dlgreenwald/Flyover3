// passthrough/main.cpp — the standalone USB <-> Serial2 ESP ROM
// loader bridge (SPEC §14, D6): the board-recovery fallback build.
//
// ~12 KB, no display, no QSPI drive, no SPI link: it boots, holds
// GPIO0 high (normal ESP boot), and waits for the host's esptool SYNC
// frame on the USB CDC. On seeing it: GPIO0 low + EN pulse (download
// mode), then it bridges USB <-> Serial2 transparently while feeding
// the hardware watchdog. Timeouts: 10 s to the loader's first answer,
// 30 s of loader silence. After leaving the bridge it resets the ESP
// back into the app (GPIO0 high + EN pulse) and waits again.
//
// Upload: pio run -e passthrough -t upload
#include <Arduino.h>
#include <Adafruit_SleepyDog.h>

#include "device/bridge.h"
#include "device/linkdev.h"   // link pin constants only

using namespace tlm;

// passthrough writes raw (the host is attached by definition here);
// the dtr gate exists only in the main app's budgeted writer
static int cdc_read(uint8_t* buf, int cap) {
    int n = 0;
    while (n < cap && Serial.available() > 0) buf[n++] = Serial.read();
    return n;
}
static int cdc_write(const uint8_t* buf, int n) {
    return (int)Serial.write(buf, (size_t)n);
}

static const BridgeIo kIo = {cdc_read, cdc_write};
static Bridge g_bridge(kIo);

void setup() {
    Serial.begin(115200);
    pinMode(kPinLinkCS, OUTPUT);
    digitalWrite(kPinLinkCS, HIGH);      // SPI link deasserted forever
    pinMode(kPinLinkReady, INPUT_PULLDOWN);
    pinMode(kPinEspEn, OUTPUT);
    digitalWrite(kPinEspEn, HIGH);
    pinMode(kPinEspGpio0, OUTPUT);
    digitalWrite(kPinEspGpio0, HIGH);
    Serial2.begin(115200);
    Watchdog.enable(16000);
    Watchdog.reset();
    Serial.println("matrix3 passthrough bridge ready");
}

void loop() {
    Watchdog.reset();

    if (!g_bridge.active() && g_bridge.check_trigger()) {
        g_bridge.enter([](void*) {
            // the proven strap: GPIO0 LOW, EN pulse, GPIO0 back to INPUT
            LinkDev::gpio0(true);
            digitalWrite(kPinEspEn, LOW);
            unsigned long t0 = millis();
            while (millis() - t0 < 100) {
                Watchdog.reset();
                delay(5);
            }
            digitalWrite(kPinEspEn, HIGH);
            while (millis() - t0 < 200) {
                Watchdog.reset();
                delay(5);
            }
            LinkDev::gpio0_input();
            Serial.println("bridge: ESP -> download mode");
        }, nullptr);
    }
    if (g_bridge.active()) {
        if (!g_bridge.task(millis())) {
            // clean exit: the task booted the ESP's app; re-strap high
            // and wait for the next SYNC (passthrough is bridge-only)
            LinkDev::gpio0(false);
            Serial.println("bridge: session ended; waiting");
        }
        return;
    }
    delay(5);
}
