// linkdev.cpp — the SPI device half of the link master (SPEC §11).
#include "linkdev.h"

#include <Arduino.h>
#include <SPI.h>

namespace tlm {

bool LinkDev::begin() {
    pinMode(kPinLinkCS, OUTPUT);
    digitalWrite(kPinLinkCS, HIGH);      // CS deasserted
    pinMode(kPinLinkReady, INPUT_PULLDOWN);
    pinMode(kPinEspEn, OUTPUT);
    digitalWrite(kPinEspEn, HIGH);       // ESP running
    pinMode(kPinEspGpio0, OUTPUT);
    digitalWrite(kPinEspGpio0, HIGH);    // normal boot strap
    SPI.begin();
    return true;
}

void LinkDev::end() {
    digitalWrite(kPinLinkCS, HIGH);      // deassert CS before releasing
    SPI.end();
}

bool LinkDev::rebegin() {
    digitalWrite(kPinLinkCS, HIGH);
    SPI.begin();
    return true;
}

bool LinkDev::xfer(const uint8_t* tx, uint8_t* rx, bool ready_1000) {
    // WAIT 1: READY high — the slave preloads its TX buffer before CS
    // falls, so we must not clock it until it says the frame is there.
    uint32_t deadline = millis() + (ready_1000 ? 1000u : 50u);
    while (digitalRead(kPinLinkReady) == LOW) {
        if ((int32_t)(millis() - deadline) >= 0) return false;
        delayMicroseconds(20);
    }

    SPI.beginTransaction(SPISettings(kSpiHz, MSBFIRST, SPI_MODE0));
    digitalWrite(kPinLinkCS, LOW);
    for (uint32_t i = 0; i < 4128u; ++i) rx[i] = SPI.transfer(tx[i]);
    digitalWrite(kPinLinkCS, HIGH);
    SPI.endTransaction();

    // WAIT 2: READY low (2 ms) — the slave flushed its buffer.
    delay(2);
    return true;
}

void LinkDev::pulse_en_start() {
    digitalWrite(kPinEspEn, LOW);
    en_low_ = true;
    en_at_ms_ = millis();
}

bool LinkDev::pulse_en_step() {
    if (!en_low_) return false;
    if ((millis() - en_at_ms_) < 100u) return true;
    digitalWrite(kPinEspEn, HIGH);   // ~100 ms low, then released
    en_low_ = false;
    return false;
}

void LinkDev::gpio0(bool low) {
    pinMode(kPinEspGpio0, OUTPUT);
    digitalWrite(kPinEspGpio0, low ? LOW : HIGH);
}

void LinkDev::gpio0_input() {
    pinMode(kPinEspGpio0, INPUT);    // the strap is only sampled at reset
}

}  // namespace tlm
