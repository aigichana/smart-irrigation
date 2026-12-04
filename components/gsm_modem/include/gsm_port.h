/**
 * @file gsm_port.h
 * @brief Hardware abstraction for the GSM modem driver.
 *
 * The driver only talks to the modem through these function pointers, so
 * the same code runs on an ESP32 (port/esp32) and in PC unit tests
 * (host_tests/mocks).
 */
#ifndef GSM_PORT_H
#define GSM_PORT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /** Write raw bytes to the modem UART. Returns bytes written or < 0. */
    int (*write)(void *io, const char *data, size_t len);

    /**
     * Read one line from the modem, waiting up to timeout_ms.
     * - Strips the trailing "\r\n" and NUL-terminates buf.
     * - Must also return the SMS prompt "> " (which has no newline).
     * - Returns the line length (0 for a blank line) or -1 on timeout.
     */
    int (*read_line)(void *io, char *buf, size_t buf_len, uint32_t timeout_ms);

    /** Monotonic milliseconds (wrap-around safe arithmetic is used). */
    uint32_t (*now_ms)(void *io);

    /** Block the calling task. */
    void (*delay_ms)(void *io, uint32_t ms);

    /** Optional (may be NULL): hardware-reset the modem, e.g. pulse RST. */
    void (*hard_reset)(void *io);

    void *io; /**< Passed back to every callback. */
} gsm_port_t;

#ifdef __cplusplus
}
#endif

#endif /* GSM_PORT_H */
