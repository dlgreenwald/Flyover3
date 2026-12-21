#pragma once
#include "Arduino.h"
typedef struct {
    struct { uint32_t val; } out1_w1ts;
    struct { uint32_t val; } out1_w1tc;
} gpio_dev_t;
extern gpio_dev_t GPIO;
