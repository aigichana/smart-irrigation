/**
 * @file sms_cmd.h
 * @brief SMS command parser and dispatcher with sender whitelist and PIN protection.
 *
 * Pure C, no hardware or OS dependencies, so it can be unit-tested on a PC.
 *
 * Message format:   <COMMAND> [PIN] [ARG...]
 *   - The command name is case-insensitive ("status" == "STATUS").
 *   - Commands marked needs_pin take the PIN as the first argument
 *     ("IMMOB 4821"); the PIN is stripped before the handler is called.
 *   - "HELP" lists commands, "HELP <CMD>" shows that command's usage.
 *
 * Security model:
 *   - Messages from numbers outside the whitelist are ignored silently
 *     (no reply, so strangers cannot make the device spend airtime).
 *   - Sender IDs can be spoofed, so dangerous commands also need a PIN.
 *   - Repeated bad PINs lock PIN commands for lockout_s seconds.
 */
#ifndef SMS_CMD_H
#define SMS_CMD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SMS_CMD_MAX_ARGS   8   /**< Max arguments after the command name (and PIN). */
#define SMS_CMD_MAX_TEXT   160 /**< Longer messages are truncated. */
#define SMS_CMD_MAX_NUMBER 20  /**< Buffer size for a normalized number ("+" + 15 digits + NUL). */

typedef enum {
    SMS_CMD_OK = 0,           /**< Handler ran; reply holds the answer. */
    SMS_CMD_ERR_UNAUTHORIZED, /**< Sender not whitelisted. Do NOT reply. */
    SMS_CMD_ERR_LOCKED,       /**< PIN commands locked after too many bad PINs. */
    SMS_CMD_ERR_BAD_PIN,      /**< Missing or wrong PIN. */
    SMS_CMD_ERR_UNKNOWN,      /**< No such command. */
    SMS_CMD_ERR_ARGS,         /**< Wrong number of arguments. */
    SMS_CMD_ERR_EMPTY,        /**< Blank message. */
    SMS_CMD_ERR_HANDLER,      /**< Handler reported failure. */
    SMS_CMD_ERR_INVALID,      /**< Bad parameters passed to sms_cmd_dispatch(). */
} sms_cmd_result_t;

/**
 * Command handler.
 * @param argc   Number of arguments (command name and PIN excluded).
 * @param argv   Arguments, NUL-terminated, case preserved.
 * @param reply  Buffer for the reply SMS. Leave empty to reply "OK".
 * @param user   The ctx->user pointer.
 * @return true on success, false on failure (reply should explain why).
 */
typedef bool (*sms_cmd_handler_t)(int argc, char *argv[], char *reply, size_t reply_len, void *user);

typedef struct {
    const char *name;          /**< e.g. "WATER" */
    uint8_t min_args;
    uint8_t max_args;
    bool needs_pin;
    sms_cmd_handler_t handler;
    const char *usage;         /**< e.g. "WATER <minutes>" */
} sms_cmd_def_t;

typedef struct {
    /* --- configuration --- */
    const sms_cmd_def_t *cmds;
    size_t n_cmds;
    const char *const *whitelist; /**< Allowed numbers, any common format. Empty = deny all. */
    size_t n_whitelist;
    const char *pin;              /**< NULL or "" disables every PIN command. */
    const char *country_code;     /**< Used to normalize local numbers, e.g. "254". */
    uint8_t max_pin_failures;     /**< 0 = never lock. */
    uint32_t lockout_s;
    void *user;                   /**< Passed to every handler. */

    /* --- runtime state (zero-initialize) --- */
    uint8_t pin_failures;
    uint32_t locked_until_s;
} sms_cmd_ctx_t;

/**
 * Normalize a phone number to E.164 ("+254712345678").
 * Accepts "+254712345678", "254712345678", "00254712345678" and local
 * "0712 345 678" (converted using @p country_code). Spaces, dashes,
 * dots and brackets are ignored.
 */
bool sms_normalize_number(const char *in, const char *country_code, char *out, size_t out_len);

/** True if @p sender matches a whitelisted number (after normalization). */
bool sms_cmd_is_authorized(const sms_cmd_ctx_t *ctx, const char *sender);

/**
 * Parse and execute one SMS.
 * @param now_s  Monotonic seconds, used for PIN lockout.
 * @param reply  Always NUL-terminated on return. Send it back unless the
 *               result is SMS_CMD_ERR_UNAUTHORIZED.
 */
sms_cmd_result_t sms_cmd_dispatch(sms_cmd_ctx_t *ctx, const char *sender, const char *text,
                                  uint32_t now_s, char *reply, size_t reply_len);

/** Case-insensitive string equality; handy inside handlers ("ON" vs "on"). */
bool sms_cmd_streq_ci(const char *a, const char *b);

/** Strict unsigned decimal parse for handler arguments: digits only, within [min, max]. */
bool sms_cmd_parse_uint(const char *s, uint32_t min, uint32_t max, uint32_t *out);

const char *sms_cmd_result_str(sms_cmd_result_t r);

#ifdef __cplusplus
}
#endif

#endif /* SMS_CMD_H */
