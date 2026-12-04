/**
 * @file sms_cmd.c
 * @brief SMS command parser and dispatcher. See sms_cmd.h.
 */
#include "sms_cmd.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* Command name + PIN + arguments. */
#define MAX_TOKENS (SMS_CMD_MAX_ARGS + 2)

static bool is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

bool sms_cmd_streq_ci(const char *a, const char *b)
{
    if (a == NULL || b == NULL) {
        return false;
    }
    while (*a != '\0' && *b != '\0') {
        if (toupper((unsigned char)*a) != toupper((unsigned char)*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == *b;
}

bool sms_cmd_parse_uint(const char *s, uint32_t min, uint32_t max, uint32_t *out)
{
    uint32_t v = 0;
    if (s == NULL || *s == '\0' || out == NULL) {
        return false;
    }
    for (; *s != '\0'; s++) {
        if (*s < '0' || *s > '9' || v > 100000000u) { /* reject before uint32 overflow */
            return false;
        }
        v = v * 10u + (uint32_t)(*s - '0');
    }
    if (v < min || v > max) {
        return false;
    }
    *out = v;
    return true;
}

bool sms_normalize_number(const char *in, const char *country_code, char *out, size_t out_len)
{
    char digits[24];
    char local[32];
    size_t n = 0;
    bool plus = false;

    if (in == NULL || out == NULL || out_len == 0) {
        return false;
    }
    out[0] = '\0';

    for (const char *p = in; *p != '\0'; p++) {
        const char c = *p;
        if (c == ' ' || c == '-' || c == '.' || c == '(' || c == ')') {
            continue;
        }
        if (c == '+' && n == 0 && !plus) {
            plus = true;
            continue;
        }
        if (c < '0' || c > '9' || n >= sizeof(digits) - 1) {
            return false;
        }
        digits[n++] = c;
    }
    digits[n] = '\0';

    const char *body = digits;
    const size_t cc_len = country_code ? strlen(country_code) : 0;

    if (plus) {
        /* Already international. */
    } else if (n > 2 && digits[0] == '0' && digits[1] == '0') {
        body = digits + 2;                       /* 00254... */
    } else if (n > 1 && digits[0] == '0' && cc_len > 0) {
        snprintf(local, sizeof(local), "%s%s", country_code, digits + 1); /* 07... */
        body = local;
    } else if (cc_len > 0 && strncmp(digits, country_code, cc_len) == 0) {
        /* 2547... : country code without '+'. */
    } else {
        return false;                            /* Can't tell which country. */
    }

    const size_t len = strlen(body);
    if (len < 8 || len > 15 || out_len < len + 2) {
        return false;
    }
    out[0] = '+';
    memcpy(out + 1, body, len + 1);
    return true;
}

bool sms_cmd_is_authorized(const sms_cmd_ctx_t *ctx, const char *sender)
{
    char who[SMS_CMD_MAX_NUMBER];
    char allowed[SMS_CMD_MAX_NUMBER];

    if (ctx == NULL || sender == NULL || ctx->whitelist == NULL || ctx->n_whitelist == 0) {
        return false;
    }
    if (!sms_normalize_number(sender, ctx->country_code, who, sizeof(who))) {
        return false;
    }
    for (size_t i = 0; i < ctx->n_whitelist; i++) {
        if (sms_normalize_number(ctx->whitelist[i], ctx->country_code, allowed, sizeof(allowed)) &&
            strcmp(who, allowed) == 0) {
            return true;
        }
    }
    return false;
}

/* Compare in time that depends only on the expected PIN's length, so the
 * number of matching leading digits can't be measured. */
static bool pin_matches(const char *expected, const char *given)
{
    const size_t le = strlen(expected);
    const size_t lg = strlen(given);
    unsigned diff = (unsigned)(le ^ lg);

    for (size_t i = 0; i < le; i++) {
        const unsigned char g = (i < lg) ? (unsigned char)given[i] : 0u;
        diff |= (unsigned)((unsigned char)expected[i] ^ g);
    }
    return diff == 0;
}

static const sms_cmd_def_t *find_cmd(const sms_cmd_ctx_t *ctx, const char *name)
{
    for (size_t i = 0; i < ctx->n_cmds; i++) {
        if (sms_cmd_streq_ci(ctx->cmds[i].name, name)) {
            return &ctx->cmds[i];
        }
    }
    return NULL;
}

static void build_help(const sms_cmd_ctx_t *ctx, const char *topic, char *reply, size_t len)
{
    if (topic != NULL) {
        const sms_cmd_def_t *def = find_cmd(ctx, topic);
        if (def != NULL) {
            snprintf(reply, len, "%s", def->usage ? def->usage : def->name);
            return;
        }
    }

    int w = snprintf(reply, len, "Cmds:");
    if (w < 0) {
        return;
    }
    size_t used = (size_t)w;
    for (size_t i = 0; i < ctx->n_cmds && used < len; i++) {
        w = snprintf(reply + used, len - used, " %s", ctx->cmds[i].name);
        if (w < 0) {
            break;
        }
        used += (size_t)w;
    }
}

static void register_bad_pin(sms_cmd_ctx_t *ctx, uint32_t now_s)
{
    if (ctx->max_pin_failures == 0) {
        return;
    }
    if (++ctx->pin_failures >= ctx->max_pin_failures) {
        ctx->locked_until_s = now_s + ctx->lockout_s;
        ctx->pin_failures = 0;
    }
}

sms_cmd_result_t sms_cmd_dispatch(sms_cmd_ctx_t *ctx, const char *sender, const char *text,
                                  uint32_t now_s, char *reply, size_t reply_len)
{
    if (reply == NULL || reply_len == 0) {
        return SMS_CMD_ERR_INVALID;
    }
    reply[0] = '\0';
    if (ctx == NULL || sender == NULL || text == NULL) {
        return SMS_CMD_ERR_INVALID;
    }
    if (!sms_cmd_is_authorized(ctx, sender)) {
        return SMS_CMD_ERR_UNAUTHORIZED;
    }

    /* Tokenize a private copy in place. */
    char buf[SMS_CMD_MAX_TEXT + 1];
    snprintf(buf, sizeof(buf), "%s", text);

    char *tok[MAX_TOKENS];
    int ntok = 0;
    bool too_many = false;
    for (char *p = buf; *p != '\0';) {
        while (*p != '\0' && is_space(*p)) {
            *p++ = '\0';
        }
        if (*p == '\0') {
            break;
        }
        if (ntok == MAX_TOKENS) {
            too_many = true;
            break;
        }
        tok[ntok++] = p;
        while (*p != '\0' && !is_space(*p)) {
            p++;
        }
    }

    if (ntok == 0) {
        snprintf(reply, reply_len, "ERR empty message. Send HELP");
        return SMS_CMD_ERR_EMPTY;
    }

    if (sms_cmd_streq_ci(tok[0], "HELP")) {
        build_help(ctx, ntok > 1 ? tok[1] : NULL, reply, reply_len);
        return SMS_CMD_OK;
    }

    const sms_cmd_def_t *def = find_cmd(ctx, tok[0]);
    if (def == NULL) {
        snprintf(reply, reply_len, "ERR unknown command. Send HELP");
        return SMS_CMD_ERR_UNKNOWN;
    }

    int first_arg = 1;
    if (def->needs_pin) {
        if (now_s < ctx->locked_until_s) {
            snprintf(reply, reply_len, "ERR locked. Try again later");
            return SMS_CMD_ERR_LOCKED;
        }
        if (ntok < 2 || ctx->pin == NULL || ctx->pin[0] == '\0' || !pin_matches(ctx->pin, tok[1])) {
            register_bad_pin(ctx, now_s);
            snprintf(reply, reply_len, "ERR bad PIN");
            return SMS_CMD_ERR_BAD_PIN;
        }
        ctx->pin_failures = 0;
        first_arg = 2;
    }

    const int argc = ntok - first_arg;
    if (too_many || argc < def->min_args || argc > def->max_args) {
        snprintf(reply, reply_len, "ERR usage: %s", def->usage ? def->usage : def->name);
        return SMS_CMD_ERR_ARGS;
    }

    if (!def->handler(argc, &tok[first_arg], reply, reply_len, ctx->user)) {
        if (reply[0] == '\0') {
            snprintf(reply, reply_len, "ERR %s failed", def->name);
        }
        return SMS_CMD_ERR_HANDLER;
    }
    if (reply[0] == '\0') {
        snprintf(reply, reply_len, "OK");
    }
    return SMS_CMD_OK;
}

const char *sms_cmd_result_str(sms_cmd_result_t r)
{
    switch (r) {
    case SMS_CMD_OK:               return "OK";
    case SMS_CMD_ERR_UNAUTHORIZED: return "UNAUTHORIZED";
    case SMS_CMD_ERR_LOCKED:       return "LOCKED";
    case SMS_CMD_ERR_BAD_PIN:      return "BAD_PIN";
    case SMS_CMD_ERR_UNKNOWN:      return "UNKNOWN";
    case SMS_CMD_ERR_ARGS:         return "ARGS";
    case SMS_CMD_ERR_EMPTY:        return "EMPTY";
    case SMS_CMD_ERR_HANDLER:      return "HANDLER";
    case SMS_CMD_ERR_INVALID:      return "INVALID";
    }
    return "?";
}
