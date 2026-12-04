/**
 * @file at_parser.h
 * @brief Stateless helpers to classify and parse AT command response lines.
 *
 * Lines are passed without their trailing "\r\n". All output pointers may
 * be NULL when the caller doesn't need that field.
 */
#ifndef AT_PARSER_H
#define AT_PARSER_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AT_LINE_EMPTY = 0, /**< Blank line. */
    AT_LINE_OK,        /**< Final result: OK. */
    AT_LINE_ERROR,     /**< Final result: ERROR. */
    AT_LINE_CME_ERROR, /**< Final result: +CME ERROR: <n> (equipment/SIM). */
    AT_LINE_CMS_ERROR, /**< Final result: +CMS ERROR: <n> (SMS). */
    AT_LINE_PROMPT,    /**< "> " - modem waits for SMS text. */
    AT_LINE_URC_CMTI,  /**< New SMS stored: +CMTI: "SM",<index>. */
    AT_LINE_URC,       /**< Other unsolicited line (RING, power warnings...). */
    AT_LINE_TEXT,      /**< Anything else: information response or echo. */
} at_line_t;

/** Classify a line. For CME/CMS errors, *err_code receives the number. */
at_line_t at_classify(const char *line, int *err_code);

/** "+CSQ: 18,0" -> -77 dBm. Returns false for "99" (unknown) or bad input. */
bool at_parse_csq(const char *line, int *rssi_dbm);

/** "+CREG: 0,1" -> stat 1. Also accepts the URC form "+CREG: 1". */
bool at_parse_creg(const char *line, int *stat);

/** "+CMTI: \"SM\",3" -> mem "SM", index 3. */
bool at_parse_cmti(const char *line, char *mem, size_t mem_len, int *index);

/** "+CMGR: \"REC UNREAD\",\"+2547...\",\"\",\"24/12/04,10:15:30+12\"" */
bool at_parse_cmgr(const char *line, char *status, size_t status_len,
                   char *sender, size_t sender_len, char *timestamp, size_t ts_len);

/** "+CMGL: 1,\"REC UNREAD\",\"+2547...\",\"\",\"24/12/04,10:15:30+12\"" */
bool at_parse_cmgl(const char *line, int *index, char *status, size_t status_len,
                   char *sender, size_t sender_len);

/** "+CMGS: 23" -> message reference 23. */
bool at_parse_cmgs(const char *line, int *mr);

#ifdef __cplusplus
}
#endif

#endif /* AT_PARSER_H */
