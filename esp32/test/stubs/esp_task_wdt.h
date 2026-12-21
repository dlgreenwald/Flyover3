#pragma once
#include "Arduino.h"
inline int esp_task_wdt_init(unsigned long, bool) { return 0; }
inline int esp_task_wdt_deinit() { return 0; }
inline int esp_task_wdt_add(void*) { return 0; }
inline int esp_task_wdt_delete(void*) { return 0; }
inline int esp_task_wdt_reset() { return 0; }
inline void* xTaskGetIdleTaskHandleForCPU(int) { return nullptr; }
