/**
 * @file gsm_modem.c
 * @brief SIM800-class GSM modem driver. See gsm_modem.h.
 */
#include "gsm_modem.h"

#include <stdio.h>
#include <string.h>

#include "at_parser.h"

#define LINE_MAX_LEN  256
#define CMD_MAX_LEN   64
#define CTRL_Z        '\x1a'
#define ESC           "\x1b"

/* Internal result of wait_final(): the "> " SMS prompt arrived. */
#define PROMPT_SEEN   (-1)

/* How to handle the lines of one command's response. */
typedef struct {
    const char *prefix;      /* information lines to capture, e.g. "+CSQ:" */
    const char *echo;        /* command text, ignored if echoed back */
    bool stop_on_prompt;     /* return PROMPT_SEEN on "> " */
    bool sms_body_follows;   /* line after each prefix line is SMS text */

    char *resp;              /* first matching information line */
    size_t resp_len;
    bool resp_captured;

    char *body;              /* first SMS body line */
    size_t body_len;
    bool body_pending;
    bool body_captured;

    int *list;               /* +CMGL indices */
    size_t list_max;
    size_t list_count;
} cmd_ctx_t;

/* ------------------------------------------------------------------------ */

static uint32_t now_ms(const gsm_modem_t *m)
{
    return m->port.now_ms(m->port.io);
}

static bool starts_with(const char *s, const char *prefix)
{
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

static void copy_str(char *dst, size_t dst_len, const char *src)
{
    if (dst == NULL || dst_len == 0) {
        return;
    }
    size_t n = strlen(src);
    if (n >= dst_len) {
        n = dst_len - 1;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void queue_pending(gsm_modem_t *m, int index)
{
    for (size_t i = 0; i < m->n_pending; i++) {
        if (m->pending[i] == index) {
            return;
        }
    }
    if (m->n_pending < GSM_PENDING_MAX) {
        m->pending[m->n_pending++] = index;
    } else {
        m->pending_overflow = true;
    }
}

static void handle_unsolicited(gsm_modem_t *m, at_line_t type, const char *line)
{
    int index;
    if (type == AT_LINE_URC_CMTI && at_parse_cmti(line, NULL, 0, &index)) {
        queue_pending(m, index);
    }
    if (m->urc_cb != NULL) {
        m->urc_cb(line, m->urc_user);
    }
}

static void on_info_line(cmd_ctx_t *c, const char *line)
{
    if (c->list != NULL) {
        int index;
        if (c->list_count < c->list_max && at_parse_cmgl(line, &index, NULL, 0, NULL, 0)) {
            c->list[c->list_count++] = index;
        }
    } else if (c->resp != NULL && !c->resp_captured) {
        copy_str(c->resp, c->resp_len, line);
        c->resp_captured = true;
    }
    if (c->sms_body_follows) {
        c->body_pending = true;
    }
}

static gsm_err_t send_raw(gsm_modem_t *m, const char *data, size_t len)
{
    const int written = m->port.write(m->port.io, data, len);
    return (written == (int)len) ? GSM_OK : GSM_ERR_IO;
}

static gsm_err_t send_cmd_line(gsm_modem_t *m, const char *cmd)
{
    char buf[CMD_MAX_LEN + 2];
    const int n = snprintf(buf, sizeof(buf), "%s\r", cmd);
    if (n < 0 || (size_t)n >= sizeof(buf)) {
        return GSM_ERR_ARG;
    }
    return send_raw(m, buf, (size_t)n);
}

/* Read lines until a final result code. Returns a gsm_err_t or PROMPT_SEEN. */
static int wait_final(gsm_modem_t *m, cmd_ctx_t *c, uint32_t timeout_ms)
{
    char line[LINE_MAX_LEN];
    const uint32_t start = now_ms(m);

    for (;;) {
        const uint32_t elapsed = now_ms(m) - start;
        if (elapsed >= timeout_ms) {
            break;
        }
        if (m->port.read_line(m->port.io, line, sizeof(line), timeout_ms - elapsed) < 0) {
            break;
        }
        m->consecutive_timeouts = 0;

        if (c->body_pending) {
            c->body_pending = false;
            if (c->body != NULL && !c->body_captured) {
                copy_str(c->body, c->body_len, line);
                c->body_captured = true;
            }
            continue;
        }

        int code = 0;
        const at_line_t type = at_classify(line, &code);
        switch (type) {
        case AT_LINE_OK:
            return GSM_OK;
        case AT_LINE_ERROR:
            m->last_err_code = -1;
            return GSM_ERR_ERROR;
        case AT_LINE_CME_ERROR:
            m->last_err_code = code;
            return GSM_ERR_CME;
        case AT_LINE_CMS_ERROR:
            m->last_err_code = code;
            return GSM_ERR_CMS;
        case AT_LINE_PROMPT:
            if (c->stop_on_prompt) {
                return PROMPT_SEEN;
            }
            break;
        case AT_LINE_URC_CMTI:
        case AT_LINE_URC:
            handle_unsolicited(m, type, line);
            break;
        case AT_LINE_TEXT:
            if (c->echo != NULL && strcmp(line, c->echo) == 0) {
                break;
            }
            if (c->prefix == NULL || starts_with(line, c->prefix)) {
                on_info_line(c, line);
            } else {
                handle_unsolicited(m, type, line);
            }
            break;
        case AT_LINE_EMPTY:
        default:
            break;
        }
    }

    m->consecutive_timeouts++;
    return GSM_ERR_TIMEOUT;
}

static bool valid_number(const char *number)
{
    size_t digits = 0;
    if (number == NULL) {
        return false;
    }
    for (const char *p = number; *p != '\0'; p++) {
        if (*p == '+' && p == number) {
            continue;
        }
        if (*p < '0' || *p > '9') {
            return false;
        }
        digits++;
    }
    return digits >= 3 && digits <= 20;
}

/* Keep printable ASCII and newlines; Ctrl-Z/ESC would end or cancel the SMS. */
static size_t sanitize_sms(const char *in, char *out, size_t max)
{
    size_t n = 0;
    for (; *in != '\0' && n < max; in++) {
        const unsigned char ch = (unsigned char)*in;
        out[n++] = (ch == '\n' || (ch >= 0x20 && ch < 0x7f)) ? (char)ch : '?';
    }
    return n;
}

static gsm_err_t configure(gsm_modem_t *m)
{
    static const char *const k_setup[] = {
        "AT+CMGF=1",          /* SMS text mode */
        "AT+CSCS=\"GSM\"",    /* GSM character set */
        "AT+CNMI=2,1,0,0,0",  /* store new SMS on SIM, notify with +CMTI */
    };
    char resp[32];
    gsm_err_t e = GSM_ERR_TIMEOUT;

    m->ready = false;

    /* Several tries: the modem may still be booting or auto-detecting the baud rate. */
    for (int i = 0; i < 10 && e != GSM_OK; i++) {
        e = gsm_cmd(m, "AT", NULL, NULL, 0, 500);
    }
    if (e != GSM_OK) {
        return e;
    }
    if ((e = gsm_cmd(m, "ATE0", NULL, NULL, 0, GSM_CMD_TIMEOUT_MS)) != GSM_OK ||
        (e = gsm_cmd(m, "AT+CMEE=1", NULL, NULL, 0, GSM_CMD_TIMEOUT_MS)) != GSM_OK ||
        (e = gsm_cmd(m, "AT+CPIN?", "+CPIN:", resp, sizeof(resp), 5000)) != GSM_OK) {
        return e;
    }
    if (strstr(resp, "READY") == NULL) {
        return GSM_ERR_NOT_READY;
    }
    for (size_t i = 0; i < sizeof(k_setup) / sizeof(k_setup[0]); i++) {
        if ((e = gsm_cmd(m, k_setup[i], NULL, NULL, 0, GSM_CMD_TIMEOUT_MS)) != GSM_OK) {
            return e;
        }
    }
    m->ready = true;
    return GSM_OK;
}

/* ------------------------------------------------------------------------ */

gsm_err_t gsm_init(gsm_modem_t *m, const gsm_port_t *port, gsm_urc_cb_t urc_cb, void *urc_user)
{
    if (m == NULL || port == NULL || port->write == NULL || port->read_line == NULL ||
        port->now_ms == NULL || port->delay_ms == NULL) {
        return GSM_ERR_ARG;
    }
    memset(m, 0, sizeof(*m));
    m->port = *port;
    m->urc_cb = urc_cb;
    m->urc_user = urc_user;
    return configure(m);
}

gsm_err_t gsm_cmd(gsm_modem_t *m, const char *cmd, const char *prefix,
                  char *resp, size_t resp_len, uint32_t timeout_ms)
{
    if (m == NULL || cmd == NULL) {
        return GSM_ERR_ARG;
    }
    if (resp != NULL && resp_len > 0) {
        resp[0] = '\0';
    }
    const gsm_err_t e = send_cmd_line(m, cmd);
    if (e != GSM_OK) {
        return e;
    }
    cmd_ctx_t c = {.prefix = prefix, .echo = cmd, .resp = resp, .resp_len = resp_len};
    return (gsm_err_t)wait_final(m, &c, timeout_ms);
}

gsm_err_t gsm_signal_dbm(gsm_modem_t *m, int *rssi_dbm)
{
    char resp[32];
    const gsm_err_t e = gsm_cmd(m, "AT+CSQ", "+CSQ:", resp, sizeof(resp), GSM_CMD_TIMEOUT_MS);
    if (e != GSM_OK) {
        return e;
    }
    return at_parse_csq(resp, rssi_dbm) ? GSM_OK : GSM_ERR_PARSE;
}

gsm_err_t gsm_registration(gsm_modem_t *m, bool *registered, int *stat)
{
    char resp[32];
    int s = 0;
    const gsm_err_t e = gsm_cmd(m, "AT+CREG?", "+CREG:", resp, sizeof(resp), GSM_CMD_TIMEOUT_MS);
    if (e != GSM_OK) {
        return e;
    }
    if (!at_parse_creg(resp, &s)) {
        return GSM_ERR_PARSE;
    }
    if (stat != NULL) {
        *stat = s;
    }
    if (registered != NULL) {
        *registered = (s == 1 || s == 5);
    }
    return GSM_OK;
}

gsm_err_t gsm_send_sms(gsm_modem_t *m, const char *number, const char *text)
{
    char cmd[CMD_MAX_LEN];
    char body[GSM_SMS_MAX_TEXT + 1];
    char resp[32];

    if (m == NULL || text == NULL || !valid_number(number)) {
        return GSM_ERR_ARG;
    }
    snprintf(cmd, sizeof(cmd), "AT+CMGS=\"%s\"", number);

    gsm_err_t e = send_cmd_line(m, cmd);
    if (e != GSM_OK) {
        return e;
    }
    cmd_ctx_t c1 = {.echo = cmd, .stop_on_prompt = true};
    int r = wait_final(m, &c1, GSM_PROMPT_TIMEOUT_MS);
    if (r != PROMPT_SEEN) {
        if (r == GSM_ERR_TIMEOUT) {
            (void)send_raw(m, ESC, 1); /* cancel, in case the prompt was missed */
        }
        return (r == GSM_OK) ? GSM_ERR_ERROR : (gsm_err_t)r;
    }

    size_t n = sanitize_sms(text, body, GSM_SMS_MAX_TEXT);
    body[n++] = CTRL_Z;
    if ((e = send_raw(m, body, n)) != GSM_OK) {
        return e;
    }

    cmd_ctx_t c2 = {.prefix = "+CMGS:", .resp = resp, .resp_len = sizeof(resp)};
    r = wait_final(m, &c2, GSM_SEND_TIMEOUT_MS);
    if (r == GSM_ERR_TIMEOUT) {
        (void)send_raw(m, ESC, 1);
    }
    return (gsm_err_t)r;
}

gsm_err_t gsm_read_sms(gsm_modem_t *m, int index, gsm_sms_t *out)
{
    char cmd[CMD_MAX_LEN];
    char header[LINE_MAX_LEN];

    if (m == NULL || out == NULL || index < 0) {
        return GSM_ERR_ARG;
    }
    memset(out, 0, sizeof(*out));
    snprintf(cmd, sizeof(cmd), "AT+CMGR=%d", index);

    gsm_err_t e = send_cmd_line(m, cmd);
    if (e != GSM_OK) {
        return e;
    }
    cmd_ctx_t c = {
        .prefix = "+CMGR:", .echo = cmd, .sms_body_follows = true,
        .resp = header, .resp_len = sizeof(header),
        .body = out->text, .body_len = sizeof(out->text),
    };
    const int r = wait_final(m, &c, 5000);
    if (r != GSM_OK) {
        return (gsm_err_t)r;
    }
    if (!c.resp_captured) {
        return GSM_ERR_EMPTY;
    }
    if (!at_parse_cmgr(header, out->status, sizeof(out->status), out->sender, sizeof(out->sender),
                       out->timestamp, sizeof(out->timestamp))) {
        return GSM_ERR_PARSE;
    }
    out->index = index;
    return GSM_OK;
}

gsm_err_t gsm_list_sms(gsm_modem_t *m, int *indices, size_t max, size_t *count)
{
    static const char cmd[] = "AT+CMGL=\"ALL\"";

    if (m == NULL || indices == NULL || count == NULL) {
        return GSM_ERR_ARG;
    }
    *count = 0;
    gsm_err_t e = send_cmd_line(m, cmd);
    if (e != GSM_OK) {
        return e;
    }
    cmd_ctx_t c = {
        .prefix = "+CMGL:", .echo = cmd, .sms_body_follows = true,
        .list = indices, .list_max = max,
    };
    e = (gsm_err_t)wait_final(m, &c, 10000);
    *count = c.list_count;
    return e;
}

gsm_err_t gsm_delete_sms(gsm_modem_t *m, int index)
{
    char cmd[CMD_MAX_LEN];
    if (m == NULL || index < 0) {
        return GSM_ERR_ARG;
    }
    snprintf(cmd, sizeof(cmd), "AT+CMGD=%d", index);
    return gsm_cmd(m, cmd, NULL, NULL, 0, 5000);
}

void gsm_poll(gsm_modem_t *m, uint32_t timeout_ms)
{
    char line[LINE_MAX_LEN];
    const uint32_t start = now_ms(m);

    for (;;) {
        const uint32_t elapsed = now_ms(m) - start;
        if (elapsed >= timeout_ms ||
            m->port.read_line(m->port.io, line, sizeof(line), timeout_ms - elapsed) < 0) {
            return;
        }
        const at_line_t type = at_classify(line, NULL);
        if (type == AT_LINE_URC || type == AT_LINE_URC_CMTI || type == AT_LINE_TEXT) {
            handle_unsolicited(m, type, line);
        }
    }
}

bool gsm_pop_new_sms(gsm_modem_t *m, int *index)
{
    if (m == NULL || index == NULL || m->n_pending == 0) {
        return false;
    }
    *index = m->pending[0];
    memmove(&m->pending[0], &m->pending[1], (m->n_pending - 1) * sizeof(m->pending[0]));
    m->n_pending--;
    return true;
}

gsm_err_t gsm_check_alive(gsm_modem_t *m)
{
    if (m == NULL) {
        return GSM_ERR_ARG;
    }
    for (int i = 0; i < 3; i++) {
        if (gsm_cmd(m, "AT", NULL, NULL, 0, GSM_CMD_TIMEOUT_MS) == GSM_OK) {
            return GSM_OK;
        }
    }
    m->ready = false;
    if (m->port.hard_reset != NULL) {
        m->port.hard_reset(m->port.io);
        m->port.delay_ms(m->port.io, GSM_BOOT_DELAY_MS);
    }
    m->resets++;
    return configure(m);
}

const char *gsm_err_str(gsm_err_t e)
{
    switch (e) {
    case GSM_OK:            return "OK";
    case GSM_ERR_ARG:       return "bad argument";
    case GSM_ERR_IO:        return "UART write failed";
    case GSM_ERR_TIMEOUT:   return "timeout";
    case GSM_ERR_ERROR:     return "ERROR";
    case GSM_ERR_CME:       return "+CME ERROR";
    case GSM_ERR_CMS:       return "+CMS ERROR";
    case GSM_ERR_PARSE:     return "unexpected response";
    case GSM_ERR_NOT_READY: return "SIM not ready";
    case GSM_ERR_EMPTY:     return "empty slot";
    }
    return "?";
}
