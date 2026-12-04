#include <string.h>

#include "sms_cmd.h"
#include "unity.h"

#define OWNER "+254712345678"
#define PIN   "4821"

/* --- fake handlers that record what they received --- */
static int g_calls;
static int g_argc;
static char g_argv[SMS_CMD_MAX_ARGS][32];

static bool record(int argc, char *argv[], char *reply, size_t reply_len, void *user)
{
    (void)reply;
    (void)reply_len;
    (void)user;
    g_calls++;
    g_argc = argc;
    for (int i = 0; i < argc && i < SMS_CMD_MAX_ARGS; i++) {
        strncpy(g_argv[i], argv[i], sizeof(g_argv[i]) - 1);
    }
    return true;
}

static bool status_handler(int argc, char *argv[], char *reply, size_t reply_len, void *user)
{
    (void)argc;
    (void)argv;
    (void)user;
    strncpy(reply, "Soil 42%", reply_len - 1);
    return true;
}

static bool failing(int argc, char *argv[], char *reply, size_t reply_len, void *user)
{
    (void)argc;
    (void)argv;
    (void)reply;
    (void)reply_len;
    (void)user;
    return false;
}

static const sms_cmd_def_t k_cmds[] = {
    {"STATUS", 0, 0, false, status_handler, "STATUS"},
    {"WATER", 1, 1, false, record, "WATER <minutes>"},
    {"IMMOB", 0, 0, true, record, "IMMOB <pin>"},
    {"FAIL", 0, 0, false, failing, "FAIL"},
};
static const char *const k_whitelist[] = {OWNER, "0722 000 111"};

static sms_cmd_ctx_t ctx;
static char reply[SMS_CMD_MAX_TEXT + 1];

void setUp(void)
{
    memset(&ctx, 0, sizeof(ctx));
    ctx.cmds = k_cmds;
    ctx.n_cmds = sizeof(k_cmds) / sizeof(k_cmds[0]);
    ctx.whitelist = k_whitelist;
    ctx.n_whitelist = 2;
    ctx.pin = PIN;
    ctx.country_code = "254";
    ctx.max_pin_failures = 3;
    ctx.lockout_s = 600;
    g_calls = 0;
    g_argc = -1;
    memset(g_argv, 0, sizeof(g_argv));
}

void tearDown(void) {}

static sms_cmd_result_t send(const char *from, const char *text, uint32_t now)
{
    return sms_cmd_dispatch(&ctx, from, text, now, reply, sizeof(reply));
}

/* --- number normalization --- */

static void test_normalize_accepts_common_kenyan_formats(void)
{
    char out[SMS_CMD_MAX_NUMBER];
    const char *const inputs[] = {
        "+254712345678", "254712345678", "00254712345678", "0712345678", "0712 345 678", "+254 (712) 345-678",
    };
    for (size_t i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++) {
        TEST_ASSERT_TRUE_MESSAGE(sms_normalize_number(inputs[i], "254", out, sizeof(out)), inputs[i]);
        TEST_ASSERT_EQUAL_STRING_MESSAGE("+254712345678", out, inputs[i]);
    }
    TEST_ASSERT_TRUE(sms_normalize_number("0110123456", "254", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("+254110123456", out);
}

static void test_normalize_rejects_garbage(void)
{
    char out[SMS_CMD_MAX_NUMBER];
    TEST_ASSERT_FALSE(sms_normalize_number("Safaricom", "254", out, sizeof(out)));
    TEST_ASSERT_FALSE(sms_normalize_number("+1234", "254", out, sizeof(out)));          /* too short */
    TEST_ASSERT_FALSE(sms_normalize_number("712345678", "254", out, sizeof(out)));      /* ambiguous */
    TEST_ASSERT_FALSE(sms_normalize_number("+2547123456789999", "254", out, sizeof(out))); /* too long */
    TEST_ASSERT_FALSE(sms_normalize_number("0712345678", NULL, out, sizeof(out)));      /* no country */
}

/* --- authorization --- */

static void test_unknown_sender_is_ignored_without_reply(void)
{
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_UNAUTHORIZED, send("+254799999999", "STATUS", 0));
    TEST_ASSERT_EQUAL_STRING("", reply);
}

static void test_whitelist_matches_any_number_format(void)
{
    TEST_ASSERT_EQUAL(SMS_CMD_OK, send("0712345678", "STATUS", 0));
    TEST_ASSERT_EQUAL(SMS_CMD_OK, send("+254722000111", "STATUS", 0));
}

static void test_empty_whitelist_denies_everyone(void)
{
    ctx.n_whitelist = 0;
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_UNAUTHORIZED, send(OWNER, "STATUS", 0));
}

/* --- parsing and dispatch --- */

static void test_command_is_case_insensitive_and_args_passed(void)
{
    TEST_ASSERT_EQUAL(SMS_CMD_OK, send(OWNER, "  water   10 \r\n", 0));
    TEST_ASSERT_EQUAL(1, g_calls);
    TEST_ASSERT_EQUAL(1, g_argc);
    TEST_ASSERT_EQUAL_STRING("10", g_argv[0]);
    TEST_ASSERT_EQUAL_STRING("OK", reply); /* default reply */
}

static void test_handler_reply_is_returned(void)
{
    TEST_ASSERT_EQUAL(SMS_CMD_OK, send(OWNER, "Status", 0));
    TEST_ASSERT_EQUAL_STRING("Soil 42%", reply);
}

static void test_unknown_command(void)
{
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_UNKNOWN, send(OWNER, "DANCE", 0));
    TEST_ASSERT_NOT_NULL(strstr(reply, "HELP"));
}

static void test_blank_message(void)
{
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_EMPTY, send(OWNER, " \r\n ", 0));
}

static void test_help_lists_commands_and_usage(void)
{
    TEST_ASSERT_EQUAL(SMS_CMD_OK, send(OWNER, "help", 0));
    TEST_ASSERT_EQUAL_STRING("Cmds: STATUS WATER IMMOB FAIL", reply);
    TEST_ASSERT_EQUAL(SMS_CMD_OK, send(OWNER, "HELP water", 0));
    TEST_ASSERT_EQUAL_STRING("WATER <minutes>", reply);
}

static void test_wrong_argument_count_shows_usage(void)
{
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_ARGS, send(OWNER, "WATER", 0));
    TEST_ASSERT_EQUAL_STRING("ERR usage: WATER <minutes>", reply);
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_ARGS, send(OWNER, "WATER 1 2", 0));
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_ARGS, send(OWNER, "WATER 1 2 3 4 5 6 7 8 9 10 11", 0));
    TEST_ASSERT_EQUAL(0, g_calls);
}

static void test_handler_failure_gets_default_message(void)
{
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_HANDLER, send(OWNER, "FAIL", 0));
    TEST_ASSERT_EQUAL_STRING("ERR FAIL failed", reply);
}

/* --- PIN protection --- */

static void test_pin_command_needs_correct_pin(void)
{
    ctx.max_pin_failures = 0; /* lockout is tested separately */
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_BAD_PIN, send(OWNER, "IMMOB", 0));
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_BAD_PIN, send(OWNER, "IMMOB 0000", 0));
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_BAD_PIN, send(OWNER, "IMMOB 48210", 0)); /* longer */
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_BAD_PIN, send(OWNER, "IMMOB 482", 0));   /* prefix */
    TEST_ASSERT_EQUAL(0, g_calls);

    TEST_ASSERT_EQUAL(SMS_CMD_OK, send(OWNER, "immob 4821", 0));
    TEST_ASSERT_EQUAL(1, g_calls);
    TEST_ASSERT_EQUAL(0, g_argc); /* PIN is not passed to the handler */
}

static void test_no_configured_pin_disables_pin_commands(void)
{
    ctx.pin = "";
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_BAD_PIN, send(OWNER, "IMMOB ", 0));
    ctx.pin = NULL;
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_BAD_PIN, send(OWNER, "IMMOB 4821", 0));
    TEST_ASSERT_EQUAL(0, g_calls);
}

static void test_lockout_after_repeated_bad_pins(void)
{
    send(OWNER, "IMMOB 1111", 100);
    send(OWNER, "IMMOB 2222", 101);
    send(OWNER, "IMMOB 3333", 102); /* third failure -> locked until 702 */

    TEST_ASSERT_EQUAL(SMS_CMD_ERR_LOCKED, send(OWNER, "IMMOB 4821", 200));
    TEST_ASSERT_EQUAL(0, g_calls);
    TEST_ASSERT_EQUAL(SMS_CMD_OK, send(OWNER, "STATUS", 200)); /* non-PIN commands still work */

    TEST_ASSERT_EQUAL(SMS_CMD_OK, send(OWNER, "IMMOB 4821", 702));
    TEST_ASSERT_EQUAL(1, g_calls);
}

static void test_good_pin_resets_failure_count(void)
{
    send(OWNER, "IMMOB 1111", 0);
    send(OWNER, "IMMOB 2222", 0);
    send(OWNER, "IMMOB 4821", 0);
    send(OWNER, "IMMOB 1111", 0);
    TEST_ASSERT_EQUAL(SMS_CMD_OK, send(OWNER, "IMMOB 4821", 0)); /* not locked */
}

static void test_parse_uint_is_strict(void)
{
    uint32_t v = 0;
    TEST_ASSERT_TRUE(sms_cmd_parse_uint("42", 0, 100, &v));
    TEST_ASSERT_EQUAL_UINT32(42, v);
    TEST_ASSERT_FALSE(sms_cmd_parse_uint("", 0, 100, &v));
    TEST_ASSERT_FALSE(sms_cmd_parse_uint("-1", 0, 100, &v));
    TEST_ASSERT_FALSE(sms_cmd_parse_uint("+1", 0, 100, &v));
    TEST_ASSERT_FALSE(sms_cmd_parse_uint("4x", 0, 100, &v));
    TEST_ASSERT_FALSE(sms_cmd_parse_uint("101", 0, 100, &v));
    TEST_ASSERT_FALSE(sms_cmd_parse_uint("99999999999999", 0, UINT32_MAX, &v)); /* no overflow wrap */
    TEST_ASSERT_EQUAL_UINT32(42, v); /* untouched on failure */
}

static void test_invalid_parameters(void)
{
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_INVALID, sms_cmd_dispatch(&ctx, OWNER, "STATUS", 0, NULL, 0));
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_INVALID, sms_cmd_dispatch(NULL, OWNER, "STATUS", 0, reply, sizeof(reply)));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_normalize_accepts_common_kenyan_formats);
    RUN_TEST(test_normalize_rejects_garbage);
    RUN_TEST(test_unknown_sender_is_ignored_without_reply);
    RUN_TEST(test_whitelist_matches_any_number_format);
    RUN_TEST(test_empty_whitelist_denies_everyone);
    RUN_TEST(test_command_is_case_insensitive_and_args_passed);
    RUN_TEST(test_handler_reply_is_returned);
    RUN_TEST(test_unknown_command);
    RUN_TEST(test_blank_message);
    RUN_TEST(test_help_lists_commands_and_usage);
    RUN_TEST(test_wrong_argument_count_shows_usage);
    RUN_TEST(test_handler_failure_gets_default_message);
    RUN_TEST(test_pin_command_needs_correct_pin);
    RUN_TEST(test_no_configured_pin_disables_pin_commands);
    RUN_TEST(test_lockout_after_repeated_bad_pins);
    RUN_TEST(test_good_pin_resets_failure_count);
    RUN_TEST(test_parse_uint_is_strict);
    RUN_TEST(test_invalid_parameters);
    return UNITY_END();
}
