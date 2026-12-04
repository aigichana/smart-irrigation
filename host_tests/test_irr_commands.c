#include <string.h>

#include "irr_commands.h"
#include "unity.h"

#define FARMER "+254712345678"

static irr_ctl_t ctl;
static irr_cmd_ctx_t cmd_ctx;
static sms_cmd_ctx_t sms;
static char reply[SMS_CMD_MAX_TEXT + 1];
static irr_inputs_t in;
static irr_outputs_t out;

static const char *const k_whitelist[] = {FARMER};

void setUp(void)
{
    irr_init(&ctl, NULL);
    cmd_ctx = (irr_cmd_ctx_t){.ctl = &ctl};
    sms = (sms_cmd_ctx_t){
        .cmds = irr_cmd_table,
        .n_cmds = irr_cmd_count,
        .whitelist = k_whitelist,
        .n_whitelist = 1,
        .country_code = "254",
        .user = &cmd_ctx,
    };
    in = (irr_inputs_t){
        .now_s = 5000, .minute_of_day = 360, .day = 1, .soil_pct = 50.0f,
        .rain_forecast_mm = -1.0f, .battery_mv = 3900,
    };
}

void tearDown(void) {}

static sms_cmd_result_t sms_in(const char *text)
{
    return sms_cmd_dispatch(&sms, "0712345678", text, 0, reply, sizeof(reply));
}

static void step(void)
{
    in.now_s++;
    irr_step(&ctl, &in, &out);
}

static void test_help_lists_irrigation_commands(void)
{
    TEST_ASSERT_EQUAL(SMS_CMD_OK, sms_in("HELP"));
    TEST_ASSERT_EQUAL_STRING("Cmds: STATUS WATER STOP AUTO CLEAR CONFIG SET", reply);
}

static void test_status(void)
{
    step();
    TEST_ASSERT_EQUAL(SMS_CMD_OK, sms_in("status"));
    TEST_ASSERT_EQUAL_STRING("Idle (soil wet) | Auto ON | Soil 50% | Today 0L | Batt 3.90V", reply);
}

static void test_water_then_stop(void)
{
    TEST_ASSERT_EQUAL(SMS_CMD_OK, sms_in("WATER 10"));
    TEST_ASSERT_EQUAL_STRING("OK watering 10 min", reply);
    step();
    TEST_ASSERT_TRUE(out.valve_on);
    TEST_ASSERT_EQUAL(600, ctl.run_limit_s);

    TEST_ASSERT_EQUAL(SMS_CMD_OK, sms_in("stop"));
    TEST_ASSERT_EQUAL_STRING("OK stopping", reply);
    step();
    TEST_ASSERT_FALSE(out.valve_on);

    TEST_ASSERT_EQUAL(SMS_CMD_OK, sms_in("STOP"));
    TEST_ASSERT_EQUAL_STRING("OK (was not watering)", reply);
}

static void test_water_rejects_bad_minutes(void)
{
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_HANDLER, sms_in("WATER 0"));
    TEST_ASSERT_EQUAL_STRING("ERR minutes must be 1-60", reply);
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_HANDLER, sms_in("WATER 61"));
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_HANDLER, sms_in("WATER ten"));
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_HANDLER, sms_in("WATER -5"));
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_ARGS, sms_in("WATER"));
}

static void test_water_refused_during_fault_then_clear(void)
{
    ctl.state = IRR_STATE_FAULT;
    ctl.fault = IRR_FAULT_NO_FLOW;
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_HANDLER, sms_in("WATER 5"));
    TEST_ASSERT_EQUAL_STRING("ERR fault: no flow. Fix it, then send CLEAR", reply);

    TEST_ASSERT_EQUAL(SMS_CMD_OK, sms_in("CLEAR"));
    TEST_ASSERT_EQUAL_STRING("OK fault cleared", reply);
    TEST_ASSERT_EQUAL(SMS_CMD_OK, sms_in("CLEAR"));
    TEST_ASSERT_EQUAL_STRING("OK no fault to clear", reply);
    TEST_ASSERT_EQUAL(SMS_CMD_OK, sms_in("WATER 5"));
}

static void test_auto_on_off(void)
{
    TEST_ASSERT_EQUAL(SMS_CMD_OK, sms_in("AUTO off"));
    TEST_ASSERT_FALSE(ctl.auto_enabled);
    TEST_ASSERT_TRUE(cmd_ctx.config_dirty);
    TEST_ASSERT_EQUAL(SMS_CMD_OK, sms_in("auto ON"));
    TEST_ASSERT_TRUE(ctl.auto_enabled);
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_HANDLER, sms_in("AUTO maybe"));
}

static void test_config_shows_settings(void)
{
    TEST_ASSERT_EQUAL(SMS_CMD_OK, sms_in("CONFIG"));
    TEST_ASSERT_EQUAL_STRING("Thresh 30-45% Win 05:00-09:00 Max 20m Soak 120m Budget 200L", reply);
}

static void test_set_thresh(void)
{
    TEST_ASSERT_EQUAL(SMS_CMD_OK, sms_in("SET THRESH 25 40"));
    TEST_ASSERT_EQUAL(25, ctl.cfg.moisture_low_pct);
    TEST_ASSERT_EQUAL(40, ctl.cfg.moisture_target_pct);
    TEST_ASSERT_TRUE(cmd_ctx.config_dirty);
    TEST_ASSERT_EQUAL_STRING("OK Thresh 25-40% Win 05:00-09:00 Max 20m Soak 120m Budget 200L", reply);

    cmd_ctx.config_dirty = false;
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_HANDLER, sms_in("SET THRESH 40 25"));
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_HANDLER, sms_in("SET THRESH 30"));
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_HANDLER, sms_in("SET THRESH 0 101"));
    TEST_ASSERT_EQUAL(25, ctl.cfg.moisture_low_pct); /* unchanged */
    TEST_ASSERT_FALSE(cmd_ctx.config_dirty);
}

static void test_set_window(void)
{
    TEST_ASSERT_EQUAL(SMS_CMD_OK, sms_in("SET WINDOW 18:30-21:00"));
    TEST_ASSERT_EQUAL(18 * 60 + 30, ctl.cfg.window_start_min);
    TEST_ASSERT_EQUAL(21 * 60, ctl.cfg.window_end_min);

    TEST_ASSERT_EQUAL(SMS_CMD_OK, sms_in("SET WINDOW 5:00-7:15"));
    TEST_ASSERT_EQUAL(5 * 60, ctl.cfg.window_start_min);

    TEST_ASSERT_EQUAL(SMS_CMD_OK, sms_in("set window any"));
    TEST_ASSERT_EQUAL(ctl.cfg.window_start_min, ctl.cfg.window_end_min);
    TEST_ASSERT_NOT_NULL(strstr(reply, "Win any"));

    TEST_ASSERT_EQUAL(SMS_CMD_ERR_HANDLER, sms_in("SET WINDOW 25:00-06:00"));
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_HANDLER, sms_in("SET WINDOW 05:00"));
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_HANDLER, sms_in("SET WINDOW 05:60-06:00"));
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_HANDLER, sms_in("SET WINDOW 06:00-06:00"));
}

static void test_set_max_soak_budget(void)
{
    TEST_ASSERT_EQUAL(SMS_CMD_OK, sms_in("SET MAX 30"));
    TEST_ASSERT_EQUAL(30 * 60, ctl.cfg.max_run_s);
    TEST_ASSERT_EQUAL(SMS_CMD_OK, sms_in("SET SOAK 90"));
    TEST_ASSERT_EQUAL(90 * 60, ctl.cfg.min_interval_s);
    TEST_ASSERT_EQUAL(SMS_CMD_OK, sms_in("SET BUDGET 0"));
    TEST_ASSERT_NOT_NULL(strstr(reply, "Budget none"));
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_HANDLER, sms_in("SET MAX 0"));
    TEST_ASSERT_EQUAL(SMS_CMD_ERR_HANDLER, sms_in("SET COLOUR blue"));
}

static void test_alert_texts(void)
{
    char s[SMS_CMD_MAX_TEXT + 1];

    in.soil_pct = 20.0f;
    step();
    TEST_ASSERT_TRUE(out.events & IRR_EVT_STARTED);
    irr_format_alert(&ctl, IRR_EVT_STARTED, s, sizeof(s));
    TEST_ASSERT_EQUAL_STRING("Watering started (auto, max 20 min). Soil 20%", s);

    irr_format_alert(&ctl, IRR_EVT_NO_FLOW, s, sizeof(s));
    TEST_ASSERT_NOT_NULL(strstr(s, "no water flow"));

    in.battery_mv = 3350;
    step();
    irr_format_alert(&ctl, IRR_EVT_LOW_BATTERY, s, sizeof(s));
    TEST_ASSERT_EQUAL_STRING("ALERT: battery low (3.35V). Watering paused until it recharges", s);

    irr_format_alert(&ctl, IRR_EVT_STOPPED, s, sizeof(s));
    TEST_ASSERT_EQUAL_STRING("Watering done: low battery. Used 0L, today 0L. Soil 20%", s);

    irr_format_alert(&ctl, IRR_EVT_DRY_TOO_LONG, s, sizeof(s));
    TEST_ASSERT_EQUAL_STRING("ALERT: soil dry (20%) for over 12 h. Not watering because: soaking", s);

    TEST_ASSERT_EQUAL(0, irr_format_alert(&ctl, 1u << 20, s, sizeof(s)));
}

static void test_every_alert_fits_in_one_sms(void)
{
    char s[256];
    in.battery_mv = 3999;
    in.soil_pct = 100.0f;
    step();
    ctl.liters_today = 99999.0f;
    ctl.run_liters = 99999.0f;
    for (uint32_t bit = 1; bit <= IRR_EVT_ALL; bit <<= 1) {
        const size_t n = irr_format_alert(&ctl, bit, s, sizeof(s));
        TEST_ASSERT_TRUE_MESSAGE(n > 0 && n <= 160, s);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_help_lists_irrigation_commands);
    RUN_TEST(test_status);
    RUN_TEST(test_water_then_stop);
    RUN_TEST(test_water_rejects_bad_minutes);
    RUN_TEST(test_water_refused_during_fault_then_clear);
    RUN_TEST(test_auto_on_off);
    RUN_TEST(test_config_shows_settings);
    RUN_TEST(test_set_thresh);
    RUN_TEST(test_set_window);
    RUN_TEST(test_set_max_soak_budget);
    RUN_TEST(test_alert_texts);
    RUN_TEST(test_every_alert_fits_in_one_sms);
    return UNITY_END();
}
