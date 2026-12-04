/**
 * @file gsm_modem.h
 * @brief Minimal, testable driver for SIM800-class GSM modems (SMS + status).
 *
 * Design notes
 *  - Blocking API. Call it from ONE task only (the "modem task"); other
 *    tasks talk to that task through queues. No internal locking.
 *  - Unsolicited result codes (URCs) that arrive in the middle of a command
 *    are not lost: +CMTI (new SMS) indices are queued and every URC is
 *    passed to the optional callback.
 *  - The input buffer is never flushed before a command, because that
 *    would throw away URCs such as +CMTI.
 *  - The line after a +CMGR/+CMGL header is always treated as SMS text,
 *    even if it says "OK" or "ERROR", so an SMS can't confuse the parser.
 *
 * Limitations
 *  - Text mode only (AT+CMGF=1), GSM character set; non-ASCII characters
 *    are sent as '?'. Only the first line of a multi-line SMS is read.
 *  - Uses AT+CREG (2G). For LTE modules (A7670/SIM7600) add AT+CEREG.
 *
 * Stack use: about 600 bytes per call; give the modem task >= 4 KB.
 */
#ifndef GSM_MODEM_H
#define GSM_MODEM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gsm_port.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GSM_SMS_MAX_TEXT      160
#define GSM_NUMBER_MAX        24
#define GSM_PENDING_MAX       8

#define GSM_CMD_TIMEOUT_MS    1000
#define GSM_PROMPT_TIMEOUT_MS 5000
#define GSM_SEND_TIMEOUT_MS   60000 /* network can take a while to accept an SMS */
#define GSM_BOOT_DELAY_MS     2000

typedef enum {
    GSM_OK = 0,
    GSM_ERR_ARG,       /**< Bad parameter (NULL, invalid number, command too long). */
    GSM_ERR_IO,        /**< UART write failed. */
    GSM_ERR_TIMEOUT,   /**< No final result in time. */
    GSM_ERR_ERROR,     /**< Modem answered ERROR. */
    GSM_ERR_CME,       /**< +CME ERROR; code in last_err_code (10 = no SIM). */
    GSM_ERR_CMS,       /**< +CMS ERROR; code in last_err_code. */
    GSM_ERR_PARSE,     /**< Response didn't have the expected format. */
    GSM_ERR_NOT_READY, /**< SIM needs a PIN/PUK. */
    GSM_ERR_EMPTY,     /**< Requested SMS slot is empty. */
} gsm_err_t;

typedef struct {
    int index;
    char status[16];               /**< "REC UNREAD", "REC READ", ... */
    char sender[GSM_NUMBER_MAX];
    char timestamp[24];            /**< "yy/MM/dd,hh:mm:ss+zz" */
    char text[GSM_SMS_MAX_TEXT + 1];
} gsm_sms_t;

/** Called for every unsolicited line (RING, +CMTI, power warnings...). */
typedef void (*gsm_urc_cb_t)(const char *line, void *user);

typedef struct {
    gsm_port_t port;
    gsm_urc_cb_t urc_cb;
    void *urc_user;
    bool ready;                    /**< Configured and SIM ready. */
    int last_err_code;             /**< From the last +CME/+CMS ERROR. */
    uint32_t consecutive_timeouts; /**< Reset whenever the modem answers. */
    uint32_t resets;               /**< Recoveries done by gsm_check_alive(). */
    int pending[GSM_PENDING_MAX];  /**< New SMS indices from +CMTI. */
    size_t n_pending;
    bool pending_overflow;         /**< Queue was full: resync with gsm_list_sms(). */
} gsm_modem_t;

/** Probe the modem and configure SMS text mode with +CMTI notifications. */
gsm_err_t gsm_init(gsm_modem_t *m, const gsm_port_t *port, gsm_urc_cb_t urc_cb, void *urc_user);

/**
 * Send one AT command and wait for its final result.
 * @param prefix  If set, the first line starting with it is copied to resp
 *                (e.g. "+CSQ:"). If NULL, the first text line is copied.
 */
gsm_err_t gsm_cmd(gsm_modem_t *m, const char *cmd, const char *prefix,
                  char *resp, size_t resp_len, uint32_t timeout_ms);

/** Signal strength in dBm (about -113 to -51). */
gsm_err_t gsm_signal_dbm(gsm_modem_t *m, int *rssi_dbm);

/** Network registration. *registered is true for home (1) or roaming (5). */
gsm_err_t gsm_registration(gsm_modem_t *m, bool *registered, int *stat);

/** Send a text SMS. Text is truncated to 160 chars; unsupported chars become '?'. */
gsm_err_t gsm_send_sms(gsm_modem_t *m, const char *number, const char *text);

/** Read the SMS stored at @p index. Returns GSM_ERR_EMPTY for an empty slot. */
gsm_err_t gsm_read_sms(gsm_modem_t *m, int index, gsm_sms_t *out);

/** List indices of all stored SMS (use at boot to catch messages missed while off). */
gsm_err_t gsm_list_sms(gsm_modem_t *m, int *indices, size_t max, size_t *count);

gsm_err_t gsm_delete_sms(gsm_modem_t *m, int index);

/** Process unsolicited lines for up to timeout_ms while idle. */
void gsm_poll(gsm_modem_t *m, uint32_t timeout_ms);

/** Pop the oldest new-SMS index reported by +CMTI. */
bool gsm_pop_new_sms(gsm_modem_t *m, int *index);

/**
 * Health check: "AT" up to 3 times. If the modem doesn't answer, hard-reset
 * it (if the port supports that) and configure it again.
 */
gsm_err_t gsm_check_alive(gsm_modem_t *m);

const char *gsm_err_str(gsm_err_t e);

#ifdef __cplusplus
}
#endif

#endif /* GSM_MODEM_H */
