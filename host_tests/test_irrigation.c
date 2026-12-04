#include <string.h>

#include "irrigation.h"
#include "unity.h"

#define HOUR 3600u

static irr_ctl_t c;
static irr_config_t cfg;
static irr_inputs_t in;
static irr_outputs_t out;
static uint32_t events; /* all events seen since the last clear_events() */

/* --- helpers ------------------------------------------------------------ */

static void step(void)
{
    irr_step(&c, &in, &out);
    events |= out.events;
}

/* Advance the simulated clock one second at a time. */
static void run_for(uint32_t seconds)
{
    for (uint32_t i = 0; i < seconds; i++) {
        in.now_s++;
        step();
    }
}

static void clear_events(void)
{
    events = 0;
}

/* Pump delivers water while the valve is open (like real hardware). */
static void run_with_pump(uint32_t seconds, float lpm)
{
    for (uint32_t i = 0; i < seconds; i++) {
        in.flow_lpm = out.valve_on ? lpm : 0.0f;
        in.now_s++;
        step();
    }
}

static void start_auto_run(void)
{
    in.soil_pct = 20.0f;
    step();
    TEST_ASSERT_EQUAL(IRR_STATE_WATERING, c.state);
    TEST_ASSERT_TRUE(out.valve_on);
}

void setUp(void)
{
    irr_config_default(&cfg);
    TEST_ASSERT_TRUE(irr_init(&c, &cfg));
    in = (irr_inputs_t){
        .now_s = 100000,
        .minute_of_day = 6 * 60, /* 06:00, inside the default 05:00-09:00 window */
        .day = 10,
        .soil_pct = 50.0f,
        .flow_lpm = 0.0f,
        .raining = false,
        .rain_forecast_mm = 0.0f,
        .battery_mv = 4000,
    };
    memset(&out, 0, sizeof(out));
    events = 0;
}

void tearDown(void) {}

/* --- deciding when to water --------------------------------------------- */

static void test_wet_soil_does_nothing(void)
{
    step();
    TEST_ASSERT_EQUAL(IRR_STATE_IDLE, c.state);
    TEST_ASSERT_FALSE(out.valve_on);
    TEST_ASSERT_EQUAL(IRR_SKIP_WET, c.last_reason);
}

static void test_dry_soil_starts_watering(void)
{
    start_auto_run();
    TEST_ASSERT_EQUAL(IRR_RUN_AUTO, c.run_kind);
    TEST_ASSERT_TRUE(events & IRR_EVT_STARTED);
}

static void test_threshold_is_strictly_below_low(void)
{
    in.soil_pct = 30.0f; /* == low threshold */
    step();
    TEST_ASSERT_EQUAL(IRR_SKIP_WET, c.last_reason);
    in.soil_pct = 29.9f;
    step();
    TEST_ASSERT_EQUAL(IRR_STATE_WATERING, c.state);
}

static void test_outside_window_waits(void)
{
    in.soil_pct = 20.0f;
    in.minute_of_day = 12 * 60;
    step();
    TEST_ASSERT_EQUAL(IRR_SKIP_WINDOW, c.last_reason);
    in.minute_of_day = 9 * 60; /* end is exclusive */
    step();
    TEST_ASSERT_EQUAL(IRR_SKIP_WINDOW, c.last_reason);
}

static void test_window_across_midnight(void)
{
    cfg.window_start_min = 21 * 60;
    cfg.window_end_min = 2 * 60;
    TEST_ASSERT_EQUAL(IRR_OK, irr_set_config(&c, &cfg));
    in.soil_pct = 20.0f;

    in.minute_of_day = 12 * 60;
    TEST_ASSERT_EQUAL(IRR_SKIP_WINDOW, irr_check_auto(&c, &in));
    in.minute_of_day = 23 * 60;
    TEST_ASSERT_EQUAL(IRR_GO, irr_check_auto(&c, &in));
    in.minute_of_day = 60;
    TEST_ASSERT_EQUAL(IRR_GO, irr_check_auto(&c, &in));
}

static void test_unknown_time_does_not_block_watering(void)
{
    in.soil_pct = 20.0f;
    in.minute_of_day = -1;
    TEST_ASSERT_EQUAL(IRR_GO, irr_check_auto(&c, &in));
}

static void test_rain_and_forecast_skip(void)
{
    in.soil_pct = 20.0f;
    in.raining = true;
    TEST_ASSERT_EQUAL(IRR_SKIP_RAINING, irr_check_auto(&c, &in));
    in.raining = false;
    in.rain_forecast_mm = 8.0f;
    TEST_ASSERT_EQUAL(IRR_SKIP_RAIN_FORECAST, irr_check_auto(&c, &in));
    in.rain_forecast_mm = -1.0f; /* forecast unavailable: don't block */
    TEST_ASSERT_EQUAL(IRR_GO, irr_check_auto(&c, &in));
}

static void test_auto_off(void)
{
    irr_set_auto(&c, false);
    in.soil_pct = 10.0f;
    step();
    TEST_ASSERT_EQUAL(IRR_SKIP_AUTO_OFF, c.last_reason);
    TEST_ASSERT_FALSE(out.valve_on);
}

/* --- ending a run -------------------------------------------------------- */

static void test_stops_when_soil_reaches_target(void)
{
    start_auto_run();
    run_with_pump(60, 5.0f);
    TEST_ASSERT_TRUE(out.valve_on);

    in.soil_pct = 45.0f;
    run_with_pump(1, 5.0f);
    TEST_ASSERT_FALSE(out.valve_on);
    TEST_ASSERT_EQUAL(IRR_STATE_COOLDOWN, c.state);
    TEST_ASSERT_EQUAL(IRR_STOP_TARGET, c.last_stop);
    TEST_ASSERT_TRUE(events & IRR_EVT_STOPPED);
}

static void test_stops_at_time_limit_even_if_still_dry(void)
{
    start_auto_run();
    run_with_pump(20 * 60 - 1, 5.0f);
    TEST_ASSERT_TRUE(out.valve_on);
    run_with_pump(1, 5.0f);
    TEST_ASSERT_FALSE(out.valve_on);
    TEST_ASSERT_EQUAL(IRR_STOP_TIME, c.last_stop);
}

static void test_rain_stops_auto_run(void)
{
    start_auto_run();
    run_with_pump(30, 5.0f);
    in.raining = true;
    run_with_pump(1, 5.0f);
    TEST_ASSERT_EQUAL(IRR_STOP_RAIN, c.last_stop);
}

static void test_counts_litres(void)
{
    start_auto_run();
    run_with_pump(120, 6.0f); /* 6 L/min for 2 min */
    TEST_ASSERT_FLOAT_WITHIN(0.2f, 12.0f, c.run_liters);
    TEST_ASSERT_FLOAT_WITHIN(0.2f, 12.0f, c.liters_today);
}

static void test_soak_time_prevents_immediate_restart(void)
{
    start_auto_run();
    run_with_pump(20 * 60, 5.0f); /* time limit, soil still dry */
    TEST_ASSERT_EQUAL(IRR_STATE_COOLDOWN, c.state);

    run_with_pump(2 * HOUR - 1, 5.0f);
    TEST_ASSERT_FALSE(out.valve_on);
    TEST_ASSERT_EQUAL(IRR_SKIP_COOLDOWN, c.last_reason);

    run_with_pump(1, 5.0f);
    TEST_ASSERT_TRUE(out.valve_on);
}

static void test_daily_budget_then_reset_next_day(void)
{
    cfg.daily_budget_l = 10.0f;
    cfg.min_interval_s = 0;
    irr_set_config(&c, &cfg);

    start_auto_run();
    run_with_pump(5 * 60, 5.0f); /* 10 L after 2 minutes */
    TEST_ASSERT_EQUAL(IRR_STOP_BUDGET, c.last_stop);
    TEST_ASSERT_FALSE(out.valve_on);
    TEST_ASSERT_EQUAL(IRR_SKIP_BUDGET, c.last_reason);

    in.day = 11;
    run_with_pump(1, 5.0f);
    TEST_ASSERT_TRUE(out.valve_on);
}

/* --- faults --------------------------------------------------------------- */

static void test_no_flow_is_a_latched_fault(void)
{
    start_auto_run();
    run_with_pump(14, 0.0f); /* within 15 s priming grace */
    TEST_ASSERT_TRUE(out.valve_on);
    run_with_pump(1, 0.0f);
    TEST_ASSERT_FALSE(out.valve_on);
    TEST_ASSERT_EQUAL(IRR_STATE_FAULT, c.state);
    TEST_ASSERT_EQUAL(IRR_FAULT_NO_FLOW, c.fault);
    TEST_ASSERT_TRUE(events & IRR_EVT_NO_FLOW);
    TEST_ASSERT_FALSE(events & IRR_EVT_STOPPED);

    /* Stays off for days, even manual runs are refused, until CLEAR. */
    run_with_pump(24 * HOUR, 5.0f);
    TEST_ASSERT_FALSE(out.valve_on);
    TEST_ASSERT_EQUAL(IRR_E_FAULT, irr_request_manual(&c, 60));

    TEST_ASSERT_EQUAL(IRR_OK, irr_clear_fault(&c));
    TEST_ASSERT_EQUAL(IRR_E_STATE, irr_clear_fault(&c));
    run_with_pump(1, 5.0f);
    TEST_ASSERT_TRUE(out.valve_on);
}

static void test_flow_dropping_mid_run_is_detected(void)
{
    start_auto_run();
    run_with_pump(300, 5.0f);
    run_with_pump(14, 0.2f); /* tank ran dry */
    TEST_ASSERT_TRUE(out.valve_on);
    run_with_pump(1, 0.2f);
    TEST_ASSERT_EQUAL(IRR_FAULT_NO_FLOW, c.fault);
}

static void test_short_flow_dip_is_tolerated(void)
{
    start_auto_run();
    run_with_pump(60, 5.0f);
    run_with_pump(10, 0.0f);
    run_with_pump(60, 5.0f);
    TEST_ASSERT_EQUAL(IRR_STATE_WATERING, c.state);
}

static void test_leak_detected_while_valve_closed(void)
{
    in.flow_lpm = 2.0f; /* valve closed, water still moving */
    run_for(30);
    TEST_ASSERT_EQUAL(IRR_STATE_IDLE, c.state); /* pipe draining is OK */
    run_for(31);
    TEST_ASSERT_EQUAL(IRR_STATE_FAULT, c.state);
    TEST_ASSERT_EQUAL(IRR_FAULT_LEAK, c.fault);
    TEST_ASSERT_TRUE(events & IRR_EVT_LEAK);
}

static void test_no_flow_sensor_skips_flow_checks(void)
{
    cfg.has_flow_sensor = false;
    irr_set_config(&c, &cfg);
    start_auto_run();
    run_for(10 * 60);
    TEST_ASSERT_EQUAL(IRR_STATE_WATERING, c.state);
    in.flow_lpm = 5.0f;
    irr_request_stop(&c);
    run_for(120);
    TEST_ASSERT_NOT_EQUAL(IRR_STATE_FAULT, c.state);
}

/* --- battery ------------------------------------------------------------ */

static void test_low_battery_blocks_and_stops_with_hysteresis(void)
{
    start_auto_run();
    run_with_pump(60, 5.0f);

    in.battery_mv = 3350;
    clear_events();
    run_with_pump(1, 5.0f);
    TEST_ASSERT_FALSE(out.valve_on);
    TEST_ASSERT_EQUAL(IRR_STOP_BATTERY, c.last_stop);
    TEST_ASSERT_TRUE(events & IRR_EVT_LOW_BATTERY);
    TEST_ASSERT_EQUAL(IRR_E_BATTERY, irr_request_manual(&c, 60));

    clear_events();
    in.battery_mv = 3500; /* above low, below low + hysteresis */
    run_with_pump(3 * HOUR, 5.0f);
    TEST_ASSERT_FALSE(out.valve_on);
    TEST_ASSERT_EQUAL(IRR_SKIP_BATTERY, c.last_reason);
    TEST_ASSERT_FALSE(events & IRR_EVT_LOW_BATTERY); /* alerted only once */

    in.battery_mv = 3600;
    run_with_pump(1, 5.0f);
    TEST_ASSERT_TRUE(out.valve_on);
}

/* --- sensor and dry alerts ---------------------------------------------- */

static void test_bad_sensor_pauses_auto_and_alerts_once(void)
{
    in.soil_pct = -1.0f;
    run_for(10);
    TEST_ASSERT_EQUAL(IRR_SKIP_SENSOR, c.last_reason);
    TEST_ASSERT_FALSE(out.valve_on);
    TEST_ASSERT_TRUE(events & IRR_EVT_SENSOR_FAULT);

    clear_events();
    run_for(10);
    TEST_ASSERT_FALSE(events & IRR_EVT_SENSOR_FAULT);

    in.soil_pct = 50.0f; /* recovers, then fails again -> new alert */
    run_for(1);
    in.soil_pct = -1.0f;
    run_for(1);
    TEST_ASSERT_TRUE(events & IRR_EVT_SENSOR_FAULT);
}

static void test_sensor_failure_ends_auto_run(void)
{
    start_auto_run();
    run_with_pump(30, 5.0f);
    in.soil_pct = -1.0f;
    run_with_pump(1, 5.0f);
    TEST_ASSERT_FALSE(out.valve_on);
    TEST_ASSERT_EQUAL(IRR_STOP_SENSOR, c.last_stop);
}

static void test_dry_too_long_alerts_once(void)
{
    irr_set_auto(&c, false);
    in.soil_pct = 15.0f;
    run_for(12 * HOUR - 1);
    TEST_ASSERT_FALSE(events & IRR_EVT_DRY_TOO_LONG);
    run_for(2);
    TEST_ASSERT_TRUE(events & IRR_EVT_DRY_TOO_LONG);
    clear_events();
    run_for(24 * HOUR);
    TEST_ASSERT_FALSE(events & IRR_EVT_DRY_TOO_LONG);
}

/* --- manual control ----------------------------------------------------- */

static void test_manual_run_ignores_soil_and_window(void)
{
    in.soil_pct = 80.0f;
    in.minute_of_day = 14 * 60;
    TEST_ASSERT_EQUAL(IRR_OK, irr_request_manual(&c, 5 * 60));
    run_with_pump(1, 5.0f);
    TEST_ASSERT_TRUE(out.valve_on);
    TEST_ASSERT_EQUAL(IRR_RUN_MANUAL, c.run_kind);

    run_with_pump(5 * 60 - 1, 5.0f);
    TEST_ASSERT_TRUE(out.valve_on);
    run_with_pump(1, 5.0f);
    TEST_ASSERT_FALSE(out.valve_on);
    TEST_ASSERT_EQUAL(IRR_STOP_TIME, c.last_stop);
}

static void test_manual_limits(void)
{
    TEST_ASSERT_EQUAL(IRR_E_ARG, irr_request_manual(&c, 0));
    TEST_ASSERT_EQUAL(IRR_E_ARG, irr_request_manual(&c, 61 * 60));
    TEST_ASSERT_EQUAL(IRR_OK, irr_request_manual(&c, 60 * 60));
}

static void test_stop_ends_run_and_cancels_pending_request(void)
{
    start_auto_run();
    run_with_pump(30, 5.0f);
    irr_request_stop(&c);
    run_with_pump(1, 5.0f);
    TEST_ASSERT_FALSE(out.valve_on);
    TEST_ASSERT_EQUAL(IRR_STOP_USER, c.last_stop);

    irr_request_manual(&c, 600);
    irr_request_stop(&c);
    run_with_pump(1, 5.0f);
    TEST_ASSERT_FALSE(out.valve_on);
}

static void test_manual_request_during_auto_run_takes_over(void)
{
    start_auto_run();
    run_with_pump(60, 5.0f);
    irr_request_manual(&c, 30 * 60);
    in.soil_pct = 60.0f; /* would end an auto run */
    run_with_pump(1, 5.0f);
    TEST_ASSERT_TRUE(out.valve_on);
    TEST_ASSERT_EQUAL(IRR_RUN_MANUAL, c.run_kind);
}

/* --- helpers and config -------------------------------------------------- */

static void test_soil_calibration(void)
{
    /* Typical ESP32 12-bit readings: dry (air) 3000, wet (water) 1200. */
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.0f, irr_soil_pct_from_raw(3000, 3000, 1200));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 100.0f, irr_soil_pct_from_raw(1200, 3000, 1200));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 50.0f, irr_soil_pct_from_raw(2100, 3000, 1200));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 100.0f, irr_soil_pct_from_raw(1100, 3000, 1200)); /* slight drift: clamp */
    TEST_ASSERT_EQUAL_FLOAT(-1.0f, irr_soil_pct_from_raw(0, 3000, 1200));    /* shorted */
    TEST_ASSERT_EQUAL_FLOAT(-1.0f, irr_soil_pct_from_raw(4095, 3000, 1200)); /* disconnected */
    TEST_ASSERT_EQUAL_FLOAT(-1.0f, irr_soil_pct_from_raw(2000, 1500, 1500)); /* not calibrated */
}

static void test_config_validation(void)
{
    irr_config_t bad = cfg;
    bad.moisture_low_pct = 50;
    bad.moisture_target_pct = 40;
    TEST_ASSERT_FALSE(irr_config_valid(&bad));
    TEST_ASSERT_EQUAL(IRR_E_ARG, irr_set_config(&c, &bad));

    bad = cfg;
    bad.window_end_min = 1440;
    TEST_ASSERT_FALSE(irr_config_valid(&bad));

    TEST_ASSERT_FALSE(irr_init(&c, &bad)); /* falls back to defaults */
    TEST_ASSERT_EQUAL(30, c.cfg.moisture_low_pct);
}

static void test_status_text(void)
{
    char s[161];
    start_auto_run();
    run_with_pump(5 * 60, 6.0f);
    irr_format_status(&c, s, sizeof(s));
    TEST_ASSERT_EQUAL_STRING("Watering auto 5/20min | Auto ON | Soil 20% | Today 30L | Batt 4.00V", s);

    irr_request_stop(&c);
    in.soil_pct = 55.0f;
    run_with_pump(1, 0.0f);
    run_with_pump(1, 0.0f);
    irr_format_status(&c, s, sizeof(s));
    TEST_ASSERT_EQUAL_STRING("Idle (soil wet) | Auto ON | Soil 55% | Today 30L | Batt 4.00V", s);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_wet_soil_does_nothing);
    RUN_TEST(test_dry_soil_starts_watering);
    RUN_TEST(test_threshold_is_strictly_below_low);
    RUN_TEST(test_outside_window_waits);
    RUN_TEST(test_window_across_midnight);
    RUN_TEST(test_unknown_time_does_not_block_watering);
    RUN_TEST(test_rain_and_forecast_skip);
    RUN_TEST(test_auto_off);
    RUN_TEST(test_stops_when_soil_reaches_target);
    RUN_TEST(test_stops_at_time_limit_even_if_still_dry);
    RUN_TEST(test_rain_stops_auto_run);
    RUN_TEST(test_counts_litres);
    RUN_TEST(test_soak_time_prevents_immediate_restart);
    RUN_TEST(test_daily_budget_then_reset_next_day);
    RUN_TEST(test_no_flow_is_a_latched_fault);
    RUN_TEST(test_flow_dropping_mid_run_is_detected);
    RUN_TEST(test_short_flow_dip_is_tolerated);
    RUN_TEST(test_leak_detected_while_valve_closed);
    RUN_TEST(test_no_flow_sensor_skips_flow_checks);
    RUN_TEST(test_low_battery_blocks_and_stops_with_hysteresis);
    RUN_TEST(test_bad_sensor_pauses_auto_and_alerts_once);
    RUN_TEST(test_sensor_failure_ends_auto_run);
    RUN_TEST(test_dry_too_long_alerts_once);
    RUN_TEST(test_manual_run_ignores_soil_and_window);
    RUN_TEST(test_manual_limits);
    RUN_TEST(test_stop_ends_run_and_cancels_pending_request);
    RUN_TEST(test_manual_request_during_auto_run_takes_over);
    RUN_TEST(test_soil_calibration);
    RUN_TEST(test_config_validation);
    RUN_TEST(test_status_text);
    return UNITY_END();
}
