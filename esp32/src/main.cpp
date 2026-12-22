// main.cpp — ESP32 half of the matrix3 dual-chip firmware (SPEC §12):
// installs the log hook, raises the task-WDT window, wires the
// clock/transport seams, then starts the three tasks:
//   link    (core 1, prio 23)  SPI slave — peripheral only
//   fetch   (core 0, prio 8)   WiFi/TLS/HTTP pipeline, snapshot producer
//   log_pump(core 0, prio 2)    ring -> UART0
// TAG before any Arduino include: the IDF-style log_x path
// (USE_ESP_IDF_LOG) resolves it as a macro in this TU.
#define TAG "esp"
#include <Arduino.h>

#include "esp_log.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "clock_esp.h"
#include "core/http.h"
#include "core/quota.h"
#include "fetcher.h"
#include "image_info.h"
#include "link_task.h"
#include "log_ring.h"
#include "nvs_kv.h"
#include "socket_esp.h"
#include "status.h"

namespace dev {

// Raise the task-WDT window to 15 s so one blocking TLS handshake
// (bounded at 8 s + DNS) cannot trip it; the fetch task feeds it
// between phases and the transport seams feed it mid-connect. The
// idle tasks are unsubscribed here (they are never the wedge risk;
// the fetch task carries the subscription).
static void wdt_setup() {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
    esp_task_wdt_deinit();
    esp_task_wdt_config_t cfg = {
        .timeout_ms = 15000,
        .idle_core_mask = 0,
        .trigger_panic = false,
    };
    esp_task_wdt_init(&cfg);
#else
    esp_task_wdt_delete(xTaskGetIdleTaskHandleForCPU(0));
    esp_task_wdt_delete(xTaskGetIdleTaskHandleForCPU(1));
    esp_task_wdt_deinit();
    esp_task_wdt_init(15, false);
#endif
}

}  // namespace dev

void setup() {
    Serial.begin(115200);
    {
        // the boot line rides the ring -> UART0 (no link needed yet)
        uint32_t t0 = millis();
        while (!Serial && millis() - t0 < 2000) delay(10);
    }
    dev::log_ring().install();          // BEFORE any esp_log output
    esp_log_level_set("*", ESP_LOG_INFO);
    // the arduino core logs "setSocketOption(): fail on 0, errno 9"
    // on every socket close (harmless — the http layer classifies
    // failures itself); silence that tag so the relay stays readable
    esp_log_level_set("WiFiClient", ESP_LOG_NONE);
    esp_log_level_set("WiFiGeneric", ESP_LOG_NONE);

    dev::nvs().begin("m3");
    dev::wdt_setup();

    // clock + transport seams (core expects injected hardware timing)
    m3::set_epoch_setter([](double e) { dev::clock_esp().set_epoch(e); });
    m3::http_now = []() -> double { return dev::clock_esp().mono(); };
    m3::http_set_sleep = [](double s) {
        vTaskDelay(pdMS_TO_TICKS((TickType_t)(s * 1000.0 + 0.5)));
    };
    auto feed = []() { esp_task_wdt_reset(); };
    m3::set_http_heartbeat(feed);
    dev::EspSocket::set_heartbeat(feed);

    dev::fetcher_start();    // first: it owns the cfg queue the link
                             // task hands CFG_SET blobs to
    dev::link_task_start();
    dev::start_log_pump();

    const dev::ImageInfo& info = dev::image_info();
    ESP_LOGI(TAG, "adsb-tracker %s (%lu) proto %u.%lu", info.fw_semver,
             (unsigned long)info.build_id, info.proto_major,
             (unsigned long)info.proto_minor);
}

void loop() {
    // everything runs in tasks; the Arduino loopTask idles
    vTaskDelay(pdMS_TO_TICKS(1000));
}
