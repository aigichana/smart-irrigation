#include "mock_port.h"

#include <stdio.h>
#include <string.h>

#define MAX_EXPECT 64
#define MAX_LINES  64
#define LINE_LEN   256

typedef struct {
    const char *match;
    const char *reply;
} expectation_t;

static expectation_t s_exp[MAX_EXPECT];
static int s_n_exp;
static int s_next_exp;

static char s_rx[MAX_LINES][LINE_LEN];
static int s_rx_head;
static int s_rx_tail;

static uint32_t s_now;
static int s_unexpected;
static int s_resets;
static char s_last_write[512];

static void queue_lines(const char *text)
{
    const char *p = text;
    for (;;) {
        const char *nl = strchr(p, '\n');
        const size_t n = nl ? (size_t)(nl - p) : strlen(p);
        if (s_rx_tail < MAX_LINES) {
            snprintf(s_rx[s_rx_tail], LINE_LEN, "%.*s", (int)n, p);
            s_rx_tail++;
        }
        if (nl == NULL) {
            break;
        }
        p = nl + 1;
    }
}

static int m_write(void *io, const char *data, size_t len)
{
    (void)io;
    const size_t n = len < sizeof(s_last_write) - 1 ? len : sizeof(s_last_write) - 1;
    memcpy(s_last_write, data, n);
    s_last_write[n] = '\0';

    if (s_next_exp >= s_n_exp || strstr(s_last_write, s_exp[s_next_exp].match) == NULL) {
        s_unexpected++;
        return (int)len;
    }
    if (s_exp[s_next_exp].reply != NULL) {
        queue_lines(s_exp[s_next_exp].reply);
    }
    s_next_exp++;
    return (int)len;
}

static int m_read_line(void *io, char *buf, size_t buf_len, uint32_t timeout_ms)
{
    (void)io;
    if (s_rx_head == s_rx_tail) {
        s_now += timeout_ms;
        return -1;
    }
    snprintf(buf, buf_len, "%s", s_rx[s_rx_head++]);
    s_now += 1;
    return (int)strlen(buf);
}

static uint32_t m_now(void *io)
{
    (void)io;
    return s_now;
}

static void m_delay(void *io, uint32_t ms)
{
    (void)io;
    s_now += ms;
}

static void m_reset(void *io)
{
    (void)io;
    s_resets++;
}

void mock_port_reset(void)
{
    s_n_exp = s_next_exp = 0;
    s_rx_head = s_rx_tail = 0;
    s_now = 1000;
    s_unexpected = s_resets = 0;
    s_last_write[0] = '\0';
}

gsm_port_t mock_port_get(void)
{
    return (gsm_port_t){
        .write = m_write,
        .read_line = m_read_line,
        .now_ms = m_now,
        .delay_ms = m_delay,
        .hard_reset = m_reset,
        .io = NULL,
    };
}

void mock_port_expect(const char *match, const char *reply)
{
    if (s_n_exp < MAX_EXPECT) {
        s_exp[s_n_exp++] = (expectation_t){match, reply};
    }
}

void mock_port_inject(const char *lines)
{
    queue_lines(lines);
}

int mock_port_unexpected_writes(void) { return s_unexpected; }
int mock_port_unmet_expectations(void) { return s_n_exp - s_next_exp; }
int mock_port_rx_pending(void) { return s_rx_tail - s_rx_head; }
int mock_port_resets(void) { return s_resets; }
const char *mock_port_last_write(void) { return s_last_write; }
