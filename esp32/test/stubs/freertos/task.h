#pragma once
#include "FreeRTOS.h"
inline BaseType_t xTaskCreatePinnedToCore(void (*fn)(void*), const char*,
                                          uint32_t, void*, uint32_t,
                                          void**, int) { (void)fn; return 1; }
inline void vTaskDelay(TickType_t) {}
inline void vTaskDelete(void*) {}
