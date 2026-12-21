#pragma once
#include "Arduino.h"
typedef uint32_t TickType_t;
typedef int BaseType_t;
#define pdMS_TO_TICKS(x) (x)
#define pdTRUE 1
#define pdFALSE 0
#define portMAX_DELAY ((TickType_t)0xffffffff)
typedef struct { uint32_t mux; } portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED { 0 }
inline void portENTER_CRITICAL(portMUX_TYPE*) {}
inline void portEXIT_CRITICAL(portMUX_TYPE*) {}
