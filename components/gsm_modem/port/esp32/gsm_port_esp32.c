/**
 * @file gsm_port_esp32.c
 * @brief ESP32 UART port for the GSM modem driver.
 */
#include "gsm_port_esp32.h"

#include <string.h>

#include "driver/gpio.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define RX_BUF_SIZE   1024
#define LINE_BUF_SIZE 256

typedef struct {
    uart_port_t uart;
    int rst_pin;
    char line[LINE_BUF_SIZE]; /* partial line kept between read_line() calls */
    size_t len;
} esp_io_t;

static esp_io_t s_io;

static int port_write(void *io, const char *data, size_t len)
{
    const esp_io_t *e = io;
    return uart_write_bytes(e->uart, data, len);
}

static uint32_t port_now_ms(void *io)
{
    (void)io;
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void port_delay_ms(void *io, uint32_t ms)
{
    (void)io;
    vTaskDelay(pdMS_TO_TICKS(ms));
}

static void port_hard_reset(void *io)
{
    const esp_io_t *e = io;
    if (e->rst_pin < 0) {
        return;
    }
    gpio_set_level(e->rst_pin, 0);
    vTaskDelay(pdMS_TO_TICKS(200));
    gpio_set_level(e->rst_pin, 1);
}

static int take_line(esp_io_t *e, char *out, size_t out_len)
{
    size_t n = e->len;
    if (n > 0 && e->line[n - 1] == '\r') {
        n--;
    }
    if (n >= out_len) {
        n = out_len - 1;
    }
    memcpy(out, e->line, n);
    out[n] = '\0';
    e->len = 0;
    return (int)n;
}

static int port_read_line(void *io, char *out, size_t out_len, uint32_t timeout_ms)
{
    esp_io_t *e = io;
    const uint32_t start = port_now_ms(io);

    if (out == NULL || out_len == 0) {
        return -1;
    }
    for (;;) {
        const uint32_t elapsed = port_now_ms(io) - start;
        if (elapsed >= timeout_ms) {
            return -1; /* any partial line stays buffered for the next call */
        }
        uint8_t c;
        if (uart_read_bytes(e->uart, &c, 1, pdMS_TO_TICKS(timeout_ms - elapsed)) <= 0) {
            continue;
        }
        if (c == '\n') {
            return take_line(e, out, out_len);
        }
        if (e->len < sizeof(e->line) - 1) {
            e->line[e->len++] = (char)c;
        }
        /* The SMS prompt "> " is not followed by a newline. */
        if (e->len == 2 && e->line[0] == '>' && e->line[1] == ' ') {
            return take_line(e, out, out_len);
        }
    }
}

esp_err_t gsm_port_esp32_init(const gsm_port_esp32_cfg_t *cfg, gsm_port_t *out)
{
    if (cfg == NULL || out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    const uart_config_t uart_cfg = {
        .baud_rate = cfg->baud,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t err = uart_driver_install(cfg->uart, RX_BUF_SIZE, 0, 0, NULL, 0);
    if (err == ESP_OK) {
        err = uart_param_config(cfg->uart, &uart_cfg);
    }
    if (err == ESP_OK) {
        err = uart_set_pin(cfg->uart, cfg->tx_pin, cfg->rx_pin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    }
    if (err != ESP_OK) {
        return err;
    }

    if (cfg->rst_pin >= 0) {
        const gpio_config_t io = {
            .pin_bit_mask = 1ULL << cfg->rst_pin,
            .mode = GPIO_MODE_OUTPUT,
        };
        gpio_config(&io);
        gpio_set_level(cfg->rst_pin, 1);
    }

    memset(&s_io, 0, sizeof(s_io));
    s_io.uart = cfg->uart;
    s_io.rst_pin = cfg->rst_pin;

    *out = (gsm_port_t){
        .write = port_write,
        .read_line = port_read_line,
        .now_ms = port_now_ms,
        .delay_ms = port_delay_ms,
        .hard_reset = (cfg->rst_pin >= 0) ? port_hard_reset : NULL,
        .io = &s_io,
    };
    return ESP_OK;
}
