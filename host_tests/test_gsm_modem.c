#include <string.h>

#include "gsm_modem.h"
#include "mock_port.h"
#include "unity.h"

static gsm_modem_t m;
static gsm_port_t port;

static char g_urc[128];
static int g_urc_count;

static void urc_cb(const char *line, void *user)
{
    (void)user;
    strncpy(g_urc, line, sizeof(g_urc) - 1);
    g_urc_count++;
}

void setUp(void)
{
    mock_port_reset();
    port = mock_port_get();
    memset(g_urc, 0, sizeof(g_urc));
    g_urc_count = 0;
}

void tearDown(void) {}

static void expect_config_after_at(void)
{
    mock_port_expect("ATE0", "OK");
    mock_port_expect("AT+CMEE=1", "OK");
    mock_port_expect("AT+CPIN?", "+CPIN: READY\n\nOK");
    mock_port_expect("AT+CMGF=1", "OK");
    mock_port_expect("AT+CSCS=\"GSM\"", "OK");
    mock_port_expect("AT+CNMI=2,1,0,0,0", "OK");
}

static void init_modem(void)
{
    mock_port_expect("AT\r", "OK");
    expect_config_after_at();
    TEST_ASSERT_EQUAL(GSM_OK, gsm_init(&m, &port, urc_cb, NULL));
}

static void assert_script_finished(void)
{
    TEST_ASSERT_EQUAL_MESSAGE(0, mock_port_unexpected_writes(), "unexpected write");
    TEST_ASSERT_EQUAL_MESSAGE(0, mock_port_unmet_expectations(), "expected write never happened");
    TEST_ASSERT_EQUAL_MESSAGE(0, mock_port_rx_pending(), "modem lines left unread");
}

/* --- init --- */

static void test_init_configures_modem_and_skips_echo(void)
{
    mock_port_expect("AT\r", "AT\nOK"); /* echo still on at power-up */
    expect_config_after_at();
    TEST_ASSERT_EQUAL(GSM_OK, gsm_init(&m, &port, NULL, NULL));
    TEST_ASSERT_TRUE(m.ready);
    assert_script_finished();
}

static void test_init_retries_while_modem_boots(void)
{
    mock_port_expect("AT\r", NULL);
    mock_port_expect("AT\r", NULL);
    mock_port_expect("AT\r", "OK");
    expect_config_after_at();
    TEST_ASSERT_EQUAL(GSM_OK, gsm_init(&m, &port, NULL, NULL));
    assert_script_finished();
}

static void test_init_reports_missing_sim(void)
{
    mock_port_expect("AT\r", "OK");
    mock_port_expect("ATE0", "OK");
    mock_port_expect("AT+CMEE=1", "OK");
    mock_port_expect("AT+CPIN?", "+CME ERROR: 10");
    TEST_ASSERT_EQUAL(GSM_ERR_CME, gsm_init(&m, &port, NULL, NULL));
    TEST_ASSERT_EQUAL(10, m.last_err_code);
    TEST_ASSERT_FALSE(m.ready);
}

static void test_init_reports_sim_pin_needed(void)
{
    mock_port_expect("AT\r", "OK");
    mock_port_expect("ATE0", "OK");
    mock_port_expect("AT+CMEE=1", "OK");
    mock_port_expect("AT+CPIN?", "+CPIN: SIM PIN\nOK");
    TEST_ASSERT_EQUAL(GSM_ERR_NOT_READY, gsm_init(&m, &port, NULL, NULL));
}

static void test_init_gives_up_when_modem_is_silent(void)
{
    for (int i = 0; i < 10; i++) {
        mock_port_expect("AT\r", NULL);
    }
    TEST_ASSERT_EQUAL(GSM_ERR_TIMEOUT, gsm_init(&m, &port, NULL, NULL));
    TEST_ASSERT_EQUAL(10, m.consecutive_timeouts);
    assert_script_finished();
}

/* --- status --- */

static void test_signal_in_dbm(void)
{
    init_modem();
    int dbm = 0;
    mock_port_expect("AT+CSQ", "+CSQ: 18,0\n\nOK");
    TEST_ASSERT_EQUAL(GSM_OK, gsm_signal_dbm(&m, &dbm));
    TEST_ASSERT_EQUAL(-77, dbm);

    mock_port_expect("AT+CSQ", "+CSQ: 99,99\nOK");
    TEST_ASSERT_EQUAL(GSM_ERR_PARSE, gsm_signal_dbm(&m, &dbm));
    assert_script_finished();
}

static void test_registration_roaming_counts(void)
{
    init_modem();
    bool reg = false;
    int stat = 0;
    mock_port_expect("AT+CREG?", "+CREG: 0,5\nOK");
    TEST_ASSERT_EQUAL(GSM_OK, gsm_registration(&m, &reg, &stat));
    TEST_ASSERT_TRUE(reg);
    TEST_ASSERT_EQUAL(5, stat);

    mock_port_expect("AT+CREG?", "+CREG: 0,2\nOK"); /* searching */
    TEST_ASSERT_EQUAL(GSM_OK, gsm_registration(&m, &reg, &stat));
    TEST_ASSERT_FALSE(reg);
}

/* --- sending SMS --- */

static void test_send_sms_success(void)
{
    init_modem();
    mock_port_expect("AT+CMGS=\"+254712345678\"\r", "\n> ");
    mock_port_expect("Pump ON 10 min\x1a", "\n+CMGS: 42\n\nOK");
    TEST_ASSERT_EQUAL(GSM_OK, gsm_send_sms(&m, "+254712345678", "Pump ON 10 min"));
    assert_script_finished();
}

static void test_send_sms_network_rejects(void)
{
    init_modem();
    mock_port_expect("AT+CMGS", "> ");
    mock_port_expect("\x1a", "+CMS ERROR: 500");
    TEST_ASSERT_EQUAL(GSM_ERR_CMS, gsm_send_sms(&m, "+254712345678", "hi"));
    TEST_ASSERT_EQUAL(500, m.last_err_code);
}

static void test_send_sms_cancels_with_esc_when_no_prompt(void)
{
    init_modem();
    mock_port_expect("AT+CMGS", NULL);
    mock_port_expect("\x1b", NULL);
    TEST_ASSERT_EQUAL(GSM_ERR_TIMEOUT, gsm_send_sms(&m, "+254712345678", "hi"));
    assert_script_finished();
}

static void test_send_sms_rejects_bad_number_without_touching_modem(void)
{
    init_modem();
    TEST_ASSERT_EQUAL(GSM_ERR_ARG, gsm_send_sms(&m, "+2547\";AT+CFUN=0", "hi"));
    TEST_ASSERT_EQUAL(GSM_ERR_ARG, gsm_send_sms(&m, NULL, "hi"));
    TEST_ASSERT_EQUAL(GSM_ERR_ARG, gsm_send_sms(&m, "", "hi"));
    assert_script_finished();
}

static void test_send_sms_replaces_control_chars(void)
{
    init_modem();
    mock_port_expect("AT+CMGS", "> ");
    mock_port_expect("a?b?c\nd\x1a", "+CMGS: 1\nOK");
    TEST_ASSERT_EQUAL(GSM_OK, gsm_send_sms(&m, "0712345678", "a\x1a" "b\x1b" "c\nd"));
    assert_script_finished();
}

static void test_send_sms_truncates_to_160_chars(void)
{
    char longtext[300];
    memset(longtext, 'x', sizeof(longtext) - 1);
    longtext[sizeof(longtext) - 1] = '\0';

    init_modem();
    mock_port_expect("AT+CMGS", "> ");
    mock_port_expect("\x1a", "+CMGS: 1\nOK");
    TEST_ASSERT_EQUAL(GSM_OK, gsm_send_sms(&m, "+254712345678", longtext));
    TEST_ASSERT_EQUAL(161, strlen(mock_port_last_write())); /* 160 chars + Ctrl-Z */
}

/* --- reading SMS --- */

static void test_read_sms_even_if_body_looks_like_ok(void)
{
    init_modem();
    gsm_sms_t sms;
    mock_port_expect("AT+CMGR=3", "+CMGR: \"REC UNREAD\",\"+254712345678\",\"\",\"24/12/04,10:15:30+12\"\nOK\n\nOK");
    TEST_ASSERT_EQUAL(GSM_OK, gsm_read_sms(&m, 3, &sms));
    TEST_ASSERT_EQUAL(3, sms.index);
    TEST_ASSERT_EQUAL_STRING("OK", sms.text);
    TEST_ASSERT_EQUAL_STRING("+254712345678", sms.sender);
    TEST_ASSERT_EQUAL_STRING("24/12/04,10:15:30+12", sms.timestamp);
    TEST_ASSERT_EQUAL_STRING("REC UNREAD", sms.status);
    assert_script_finished(); /* the real OK was consumed, nothing left over */
}

static void test_read_empty_slot(void)
{
    init_modem();
    gsm_sms_t sms;
    mock_port_expect("AT+CMGR=9", "OK");
    TEST_ASSERT_EQUAL(GSM_ERR_EMPTY, gsm_read_sms(&m, 9, &sms));
}

static void test_list_sms_returns_indices(void)
{
    init_modem();
    int idx[8];
    size_t n = 0;
    mock_port_expect("AT+CMGL=\"ALL\"",
                     "+CMGL: 1,\"REC READ\",\"+254712345678\",\"\",\"24/12/04,10:15:30+12\"\n"
                     "STATUS\n"
                     "+CMGL: 4,\"REC UNREAD\",\"+254712345678\",\"\",\"24/12/04,10:16:00+12\"\n"
                     "+CMGL: 99,\"fake header in body\"\n"
                     "\nOK");
    TEST_ASSERT_EQUAL(GSM_OK, gsm_list_sms(&m, idx, 8, &n));
    TEST_ASSERT_EQUAL(2, n);
    TEST_ASSERT_EQUAL(1, idx[0]);
    TEST_ASSERT_EQUAL(4, idx[1]);
}

static void test_delete_sms(void)
{
    init_modem();
    mock_port_expect("AT+CMGD=4\r", "OK");
    TEST_ASSERT_EQUAL(GSM_OK, gsm_delete_sms(&m, 4));
    assert_script_finished();
}

/* --- unsolicited messages --- */

static void test_new_sms_during_command_is_not_lost(void)
{
    init_modem();
    int dbm = 0, index = -1;
    mock_port_expect("AT+CSQ", "+CMTI: \"SM\",4\n+CSQ: 20,0\nOK");
    TEST_ASSERT_EQUAL(GSM_OK, gsm_signal_dbm(&m, &dbm));
    TEST_ASSERT_EQUAL(-73, dbm);
    TEST_ASSERT_TRUE(gsm_pop_new_sms(&m, &index));
    TEST_ASSERT_EQUAL(4, index);
    TEST_ASSERT_FALSE(gsm_pop_new_sms(&m, &index));
}

static void test_poll_queues_sms_in_order_without_duplicates(void)
{
    init_modem();
    int index = -1;
    mock_port_inject("+CMTI: \"SM\",7\n+CMTI: \"SM\",2\n+CMTI: \"SM\",7\nRING");
    gsm_poll(&m, 100);
    TEST_ASSERT_TRUE(gsm_pop_new_sms(&m, &index));
    TEST_ASSERT_EQUAL(7, index);
    TEST_ASSERT_TRUE(gsm_pop_new_sms(&m, &index));
    TEST_ASSERT_EQUAL(2, index);
    TEST_ASSERT_FALSE(gsm_pop_new_sms(&m, &index));
    TEST_ASSERT_EQUAL(4, g_urc_count);
    TEST_ASSERT_EQUAL_STRING("RING", g_urc);
}

static void test_pending_queue_overflow_is_flagged(void)
{
    init_modem();
    mock_port_inject("+CMTI: \"SM\",1\n+CMTI: \"SM\",2\n+CMTI: \"SM\",3\n+CMTI: \"SM\",4\n"
                     "+CMTI: \"SM\",5\n+CMTI: \"SM\",6\n+CMTI: \"SM\",7\n+CMTI: \"SM\",8\n+CMTI: \"SM\",9");
    gsm_poll(&m, 100);
    TEST_ASSERT_EQUAL(GSM_PENDING_MAX, m.n_pending);
    TEST_ASSERT_TRUE(m.pending_overflow);
}

/* --- recovery --- */

static void test_check_alive_ok(void)
{
    init_modem();
    mock_port_expect("AT\r", "OK");
    TEST_ASSERT_EQUAL(GSM_OK, gsm_check_alive(&m));
    TEST_ASSERT_EQUAL(0, mock_port_resets());
}

static void test_check_alive_recovers_hung_modem(void)
{
    init_modem();
    mock_port_expect("AT\r", NULL);
    mock_port_expect("AT\r", NULL);
    mock_port_expect("AT\r", NULL);
    mock_port_expect("AT\r", "OK"); /* after hard reset */
    expect_config_after_at();
    TEST_ASSERT_EQUAL(GSM_OK, gsm_check_alive(&m));
    TEST_ASSERT_EQUAL(1, mock_port_resets());
    TEST_ASSERT_EQUAL(1, m.resets);
    TEST_ASSERT_TRUE(m.ready);
    assert_script_finished();
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_init_configures_modem_and_skips_echo);
    RUN_TEST(test_init_retries_while_modem_boots);
    RUN_TEST(test_init_reports_missing_sim);
    RUN_TEST(test_init_reports_sim_pin_needed);
    RUN_TEST(test_init_gives_up_when_modem_is_silent);
    RUN_TEST(test_signal_in_dbm);
    RUN_TEST(test_registration_roaming_counts);
    RUN_TEST(test_send_sms_success);
    RUN_TEST(test_send_sms_network_rejects);
    RUN_TEST(test_send_sms_cancels_with_esc_when_no_prompt);
    RUN_TEST(test_send_sms_rejects_bad_number_without_touching_modem);
    RUN_TEST(test_send_sms_replaces_control_chars);
    RUN_TEST(test_send_sms_truncates_to_160_chars);
    RUN_TEST(test_read_sms_even_if_body_looks_like_ok);
    RUN_TEST(test_read_empty_slot);
    RUN_TEST(test_list_sms_returns_indices);
    RUN_TEST(test_delete_sms);
    RUN_TEST(test_new_sms_during_command_is_not_lost);
    RUN_TEST(test_poll_queues_sms_in_order_without_duplicates);
    RUN_TEST(test_pending_queue_overflow_is_flagged);
    RUN_TEST(test_check_alive_ok);
    RUN_TEST(test_check_alive_recovers_hung_modem);
    return UNITY_END();
}
