/**
 * @file at_parser.c
 * @brief AT response line classification and parsing. See at_parser.h.
 */
#include "at_parser.h"

#include <stdlib.h>
#include <string.h>

static bool starts_with(const char *s, const char *prefix)
{
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

/* Lines the modem sends on its own, outside any command response. */
static const char *const k_urcs[] = {
    "RING", "NO CARRIER", "+CLIP:", "Call Ready", "SMS Ready", "RDY",
    "NORMAL POWER DOWN", "UNDER-VOLTAGE", "OVER-VOLTAGE", "+CMT:", "+CDS:",
};

at_line_t at_classify(const char *line, int *err_code)
{
    if (line == NULL || line[0] == '\0') {
        return AT_LINE_EMPTY;
    }
    if (strcmp(line, "OK") == 0) {
        return AT_LINE_OK;
    }
    if (strcmp(line, "ERROR") == 0) {
        return AT_LINE_ERROR;
    }
    if (starts_with(line, "+CME ERROR:")) {
        if (err_code) {
            *err_code = atoi(line + strlen("+CME ERROR:"));
        }
        return AT_LINE_CME_ERROR;
    }
    if (starts_with(line, "+CMS ERROR:")) {
        if (err_code) {
            *err_code = atoi(line + strlen("+CMS ERROR:"));
        }
        return AT_LINE_CMS_ERROR;
    }
    if (strcmp(line, ">") == 0 || strcmp(line, "> ") == 0) {
        return AT_LINE_PROMPT;
    }
    if (starts_with(line, "+CMTI:")) {
        return AT_LINE_URC_CMTI;
    }
    for (size_t i = 0; i < sizeof(k_urcs) / sizeof(k_urcs[0]); i++) {
        if (starts_with(line, k_urcs[i])) {
            return AT_LINE_URC;
        }
    }
    return AT_LINE_TEXT;
}

/* Returns the text after "<prefix>" and any spaces, or NULL if no match. */
static const char *after_prefix(const char *line, const char *prefix)
{
    if (line == NULL || !starts_with(line, prefix)) {
        return NULL;
    }
    line += strlen(prefix);
    while (*line == ' ') {
        line++;
    }
    return line;
}

/*
 * Read one comma-separated field, honouring double quotes so that
 * "24/12/04,10:15:30+12" stays one field. Advances *p to the next field,
 * or sets it to NULL after the last one. Returns false if *p is NULL.
 */
static bool next_field(const char **p, char *out, size_t out_len)
{
    const char *s = *p;
    size_t n = 0;
    bool quoted = false;

    if (s == NULL) {
        return false;
    }
    while (*s == ' ') {
        s++;
    }
    if (*s == '"') {
        quoted = true;
        s++;
    }
    while (*s != '\0') {
        if (quoted && *s == '"') {
            quoted = false;
            s++;
            continue;
        }
        if (!quoted && *s == ',') {
            break;
        }
        if (out != NULL && n + 1 < out_len) {
            out[n++] = *s;
        }
        s++;
    }
    if (out != NULL && out_len > 0) {
        out[n] = '\0';
    }
    *p = (*s == ',') ? s + 1 : NULL;
    return true;
}

static bool to_int(const char *s, int *out)
{
    char *end = NULL;
    if (s == NULL || *s == '\0') {
        return false;
    }
    const long v = strtol(s, &end, 10);
    if (*end != '\0') {
        return false;
    }
    if (out) {
        *out = (int)v;
    }
    return true;
}

bool at_parse_csq(const char *line, int *rssi_dbm)
{
    const char *p = after_prefix(line, "+CSQ:");
    char f[8];
    int raw;

    if (!next_field(&p, f, sizeof(f)) || !to_int(f, &raw) || raw < 0 || raw > 31) {
        return false; /* 99 = not known / not detectable */
    }
    if (rssi_dbm) {
        *rssi_dbm = -113 + 2 * raw;
    }
    return true;
}

bool at_parse_creg(const char *line, int *stat)
{
    const char *p = after_prefix(line, "+CREG:");
    char f1[8];
    char f2[8];

    if (!next_field(&p, f1, sizeof(f1))) {
        return false;
    }
    if (p == NULL) {
        return to_int(f1, stat); /* URC form: +CREG: <stat> */
    }
    return next_field(&p, f2, sizeof(f2)) && to_int(f2, stat); /* +CREG: <n>,<stat> */
}

bool at_parse_cmti(const char *line, char *mem, size_t mem_len, int *index)
{
    const char *p = after_prefix(line, "+CMTI:");
    char f[8];

    return next_field(&p, mem, mem_len) && next_field(&p, f, sizeof(f)) && to_int(f, index);
}

bool at_parse_cmgr(const char *line, char *status, size_t status_len,
                   char *sender, size_t sender_len, char *timestamp, size_t ts_len)
{
    const char *p = after_prefix(line, "+CMGR:");

    return next_field(&p, status, status_len) &&
           next_field(&p, sender, sender_len) &&
           next_field(&p, NULL, 0) &&                /* alpha (phonebook name) */
           next_field(&p, timestamp, ts_len);
}

bool at_parse_cmgl(const char *line, int *index, char *status, size_t status_len,
                   char *sender, size_t sender_len)
{
    const char *p = after_prefix(line, "+CMGL:");
    char f[8];

    return next_field(&p, f, sizeof(f)) && to_int(f, index) &&
           next_field(&p, status, status_len) &&
           next_field(&p, sender, sender_len);
}

bool at_parse_cmgs(const char *line, int *mr)
{
    const char *p = after_prefix(line, "+CMGS:");
    char f[8];

    return next_field(&p, f, sizeof(f)) && to_int(f, mr);
}
