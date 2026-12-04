/**
 * @file gsm_port_esp32.h
 * @brief ESP32 (ESP-IDF) implementation of gsm_port_t over a UART.
 */
#ifndef GSM_PORT_ESP32_H
#define GSM_PORT_ESP32_H

#include "driver/uart.h"
#include "esp_err.h"
#include "gsm_port.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uart_port_t uart;  /**< e.g. UART_NUM_2 */
    int tx_pin;        /**< ESP32 TX -> modem RX */
    int rx_pin;        /**< ESP32 RX <- modem TX */
    int rst_pin;       /**< Modem RST (active low), or -1 if not wired */
    int baud;          /**< SIM800L default: 9600 or auto-baud */
} gsm_port_esp32_cfg_t;

/** Install the UART driver and fill @p out. Supports one modem per firmware. */
esp_err_t gsm_port_esp32_init(const gsm_port_esp32_cfg_t *cfg, gsm_port_t *out);

#ifdef __cplusplus
}
#endif

#endif /* GSM_PORT_ESP32_H */
