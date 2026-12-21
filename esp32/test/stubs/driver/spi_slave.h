#pragma once
#include "Arduino.h"
#include "gpio.h"
typedef struct {
    int mosi_io_num, miso_io_num, sclk_io_num, quadwp_io_num, quadhd_io_num;
    int max_transfer_sz;
    uint32_t flags;
    int intr_flags;
} spi_bus_config_t;
typedef void (*post_setup_cb_t)(struct spi_slave_transaction_t*);
typedef struct {
    uint8_t mode;
    int queue_size;
    uint32_t flags;
    post_setup_cb_t post_setup_cb;
    int spics_io_num;
} spi_slave_interface_config_t;
typedef struct spi_slave_transaction_t {
    size_t length;
    size_t trans_len;
    const void* tx_buffer;
    void* rx_buffer;
    void* user;
} spi_slave_transaction_t;
#define SPI2_HOST 1
#define SPI_DMA_CH_AUTO 3
inline esp_err_t spi_slave_initialize(int, const spi_bus_config_t*,
                                      const spi_slave_interface_config_t*,
                                      int) { return 0; }
inline esp_err_t spi_slave_queue_trans(int, const spi_slave_transaction_t*,
                                       TickType_t) { return 0; }
inline esp_err_t spi_slave_get_trans_result(int, spi_slave_transaction_t**,
                                            TickType_t) { return 0; }
