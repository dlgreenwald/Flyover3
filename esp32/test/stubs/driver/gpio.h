#pragma once
#include "Arduino.h"
typedef enum { GPIO_NUM_0 = 0, GPIO_NUM_5 = 5, GPIO_NUM_14 = 14,
               GPIO_NUM_18 = 18, GPIO_NUM_23 = 23, GPIO_NUM_33 = 33,
               GPIO_NUM_34 = 34 } gpio_num_t;
typedef struct {
    uint64_t pin_bit_mask;
    int mode;
    int pull_up_en;
    int pull_down_en;
    int intr_type;
} gpio_config_t;
inline int gpio_config(const gpio_config_t*) { return 0; }
#define GPIO_MODE_OUTPUT 2
#define GPIO_MODE_INPUT 1
