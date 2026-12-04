/**
 * @file mock_port.h
 * @brief Scripted fake modem for testing gsm_modem on a PC.
 *
 * Usage:
 *   mock_port_expect("AT+CSQ", "+CSQ: 18,0\nOK");
 *     -> when the driver writes something containing "AT+CSQ", the lines
 *        "+CSQ: 18,0" and "OK" become readable. Pass NULL as the reply to
 *        simulate a modem that never answers (read_line times out).
 *
 * Time is simulated: a timed-out read advances the clock by the full
 * timeout, so tests with 60 s timeouts still run instantly.
 */
#ifndef MOCK_PORT_H
#define MOCK_PORT_H

#include "gsm_port.h"

void mock_port_reset(void);
gsm_port_t mock_port_get(void);

/** Expect the next write to contain @p match, then queue @p reply lines ('\n'-separated). */
void mock_port_expect(const char *match, const char *reply);

/** Make lines readable right now, as if the modem sent them unprompted. */
void mock_port_inject(const char *lines);

int mock_port_unexpected_writes(void);   /**< Writes that didn't match an expectation. */
int mock_port_unmet_expectations(void);  /**< Expectations never triggered. */
int mock_port_rx_pending(void);          /**< Lines queued but never read. */
int mock_port_resets(void);              /**< hard_reset() calls. */
const char *mock_port_last_write(void);

#endif /* MOCK_PORT_H */
