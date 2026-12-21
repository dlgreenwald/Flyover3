#pragma once
#include "FreeRTOS.h"
struct QueueDummy;
typedef QueueDummy* QueueHandle_t;
inline QueueHandle_t xQueueCreate(unsigned, size_t) { return nullptr; }
inline BaseType_t xQueueSend(QueueHandle_t, const void*, TickType_t) { return pdTRUE; }
inline BaseType_t xQueueReceive(QueueHandle_t, void*, TickType_t) { return pdFALSE; }
