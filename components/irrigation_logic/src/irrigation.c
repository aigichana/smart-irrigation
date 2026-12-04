/**
 * @file irrigation.c
 * @brief Irrigation controller state machine. See irrigation.h.
 */
#include "irrigation.h"

#include <stdio.h>
#include <string.h>

#define MINUTES_PER_DAY 1440

static bool soil_valid(float pct)
{
    return pct >= 0.0f && pct <= 100.0f; /* also false for NaN */
}

static bool in_window(const irr_config_t *cfg, int minute)
{
    const int start = cfg->window_start_min;
    const int end = cfg->window_end_min;

    /* Unknown time (RTC lost power): don't block watering. Run limits and
     * the daily budget still protect against over-watering. */
    if (minute < 0 || start == end) {
        return true;
    }
    if (start < end) {
        return minute >= start && minute < end;
    }
    return minute >= start || minute < end; /* window wraps past midnight */
}

void irr_config_default(irr_config_t *cfg)
{
    *cfg = (irr_config_t){
        .moisture_low_pct = 30,
        .moisture_target_pct = 45,
        .max_run_s = 20 * 60,
        .max_manual_s = 60 * 60,
        .min_interval_s = 2 * 60 * 60,
        .window_start_min = 5 * 60,  /* 05:00 - 09:00: less evaporation */
        .window_end_min = 9 * 60,
        .rain_skip_mm = 5.0f,
        .has_flow_sensor = true,
        .flow_min_lpm = 1.0f,
        .flow_grace_s = 15,
        .leak_lpm = 0.3f,
        .leak_s = 60,
        .daily_budget_l = 200.0f,
        .batt_low_mv = 3400,         /* 1-cell Li-ion */
        .batt_hyst_mv = 200,
        .dry_alert_s = 12 * 60 * 60,
    };
}

bool irr_config_valid(const irr_config_t *cfg)
{
    return cfg != NULL &&
           cfg->moisture_low_pct < cfg->moisture_target_pct &&
           cfg->moisture_target_pct <= 100 &&
           cfg->max_run_s > 0 && cfg->max_manual_s > 0 &&
           cfg->window_start_min >= 0 && cfg->window_start_min < MINUTES_PER_DAY &&
           cfg->window_end_min >= 0 && cfg->window_end_min < MINUTES_PER_DAY &&
           cfg->rain_skip_mm >= 0.0f &&
           cfg->daily_budget_l >= 0.0f &&
           (!cfg->has_flow_sensor || (cfg->flow_min_lpm > 0.0f && cfg->leak_lpm >= 0.0f));
}

bool irr_init(irr_ctl_t *c, const irr_config_t *cfg)
{
    const bool ok = (cfg == NULL) || irr_config_valid(cfg);

    memset(c, 0, sizeof(*c));
    if (cfg != NULL && ok) {
        c->cfg = *cfg;
    } else {
        irr_config_default(&c->cfg);
    }
    c->auto_enabled = true;
    c->state = IRR_STATE_IDLE;
    c->day = -1;
    c->last_in.soil_pct = -1.0f;
    c->last_in.rain_forecast_mm = -1.0f;
    return ok;
}

irr_reason_t irr_check_auto(const irr_ctl_t *c, const irr_inputs_t *in)
{
    const irr_config_t *cfg = &c->cfg;

    if (!c->auto_enabled) {
        return IRR_SKIP_AUTO_OFF;
    }
    if (c->state == IRR_STATE_FAULT) {
        return IRR_SKIP_FAULT;
    }
    if (c->state == IRR_STATE_WATERING) {
        return IRR_SKIP_BUSY;
    }
    if (!soil_valid(in->soil_pct)) {
        return IRR_SKIP_SENSOR;
    }
    if (in->soil_pct >= (float)cfg->moisture_low_pct) {
        return IRR_SKIP_WET;
    }
    if (in->raining) {
        return IRR_SKIP_RAINING;
    }
    if (cfg->rain_skip_mm > 0.0f && in->rain_forecast_mm >= cfg->rain_skip_mm) {
        return IRR_SKIP_RAIN_FORECAST;
    }
    if (!in_window(cfg, in->minute_of_day)) {
        return IRR_SKIP_WINDOW;
    }
    if (c->has_run && in->now_s - c->last_end_s < cfg->min_interval_s) {
        return IRR_SKIP_COOLDOWN;
    }
    if (cfg->daily_budget_l > 0.0f && c->liters_today >= cfg->daily_budget_l) {
        return IRR_SKIP_BUDGET;
    }
    if (c->batt_low) {
        return IRR_SKIP_BATTERY;
    }
    return IRR_GO;
}

static void start_run(irr_ctl_t *c, irr_run_t kind, uint32_t limit_s, uint32_t now, irr_outputs_t *out)
{
    c->state = IRR_STATE_WATERING;
    c->run_kind = kind;
    c->run_start_s = now;
    c->run_limit_s = limit_s;
    c->run_liters = 0.0f;
    c->low_flow_since_s = now;
    c->leak_tracking = false;
    c->last_stop = IRR_STOP_NONE;
    out->valve_on = true;
    out->events |= IRR_EVT_STARTED;
}

static void end_run(irr_ctl_t *c, irr_stop_t why, uint32_t now, irr_outputs_t *out)
{
    c->last_stop = why;
    c->last_end_s = now;
    c->has_run = true;
    out->valve_on = false;
    if (why == IRR_STOP_NO_FLOW) {
        c->state = IRR_STATE_FAULT;
        c->fault = IRR_FAULT_NO_FLOW;
        out->events |= IRR_EVT_NO_FLOW;
    } else {
        c->state = IRR_STATE_COOLDOWN;
        out->events |= IRR_EVT_STOPPED;
    }
}

static irr_stop_t check_stop(const irr_ctl_t *c, const irr_inputs_t *in)
{
    const irr_config_t *cfg = &c->cfg;
    const uint32_t now = in->now_s;

    if (c->stop_req) {
        return IRR_STOP_USER;
    }
    if (c->batt_low) {
        return IRR_STOP_BATTERY;
    }
    if (cfg->has_flow_sensor && now - c->low_flow_since_s >= cfg->flow_grace_s) {
        return IRR_STOP_NO_FLOW;
    }
    if (now - c->run_start_s >= c->run_limit_s) {
        return IRR_STOP_TIME;
    }
    if (c->run_kind == IRR_RUN_AUTO) {
        if (!soil_valid(in->soil_pct)) {
            return IRR_STOP_SENSOR;
        }
        if (in->soil_pct >= (float)cfg->moisture_target_pct) {
            return IRR_STOP_TARGET;
        }
        if (in->raining) {
            return IRR_STOP_RAIN;
        }
        if (cfg->daily_budget_l > 0.0f && c->liters_today >= cfg->daily_budget_l) {
            return IRR_STOP_BUDGET;
        }
    }
    return IRR_STOP_NONE;
}

/* Water flowing while the valve is closed: leak or stuck valve. */
static bool check_leak(irr_ctl_t *c, const irr_inputs_t *in, irr_outputs_t *out)
{
    if (!c->cfg.has_flow_sensor || in->flow_lpm <= c->cfg.leak_lpm) {
        c->leak_tracking = false;
        return false;
    }
    if (!c->leak_tracking) {
        c->leak_tracking = true;
        c->leak_since_s = in->now_s;
        return false;
    }
    if (in->now_s - c->leak_since_s < c->cfg.leak_s) {
        return false;
    }
    c->state = IRR_STATE_FAULT;
    c->fault = IRR_FAULT_LEAK;
    c->leak_tracking = false;
    out->events |= IRR_EVT_LEAK;
    return true;
}

static void update_alerts(irr_ctl_t *c, const irr_inputs_t *in, bool soil_ok, irr_outputs_t *out)
{
    const irr_config_t *cfg = &c->cfg;

    /* Battery, with hysteresis so a voltage near the limit doesn't flap. */
    if (in->battery_mv > 0) {
        if (!c->batt_low && in->battery_mv < cfg->batt_low_mv) {
            c->batt_low = true;
            out->events |= IRR_EVT_LOW_BATTERY;
        } else if (c->batt_low && in->battery_mv >= (uint32_t)cfg->batt_low_mv + cfg->batt_hyst_mv) {
            c->batt_low = false;
        }
    }

    /* Sensor: alert once per failure. */
    if (!soil_ok) {
        if (!c->sensor_bad) {
            c->sensor_bad = true;
            out->events |= IRR_EVT_SENSOR_FAULT;
        }
    } else {
        c->sensor_bad = false;
    }

    /* Dry for too long (watering blocked or not helping): alert once per episode. */
    if (soil_ok && in->soil_pct < (float)cfg->moisture_low_pct) {
        if (!c->dry_tracking) {
            c->dry_tracking = true;
            c->dry_since_s = in->now_s;
        } else if (!c->dry_alerted && cfg->dry_alert_s > 0 && in->now_s - c->dry_since_s >= cfg->dry_alert_s) {
            c->dry_alerted = true;
            out->events |= IRR_EVT_DRY_TOO_LONG;
        }
    } else if (soil_ok) {
        c->dry_tracking = false;
        c->dry_alerted = false;
    }
}

void irr_step(irr_ctl_t *c, const irr_inputs_t *in, irr_outputs_t *out)
{
    const irr_config_t *cfg = &c->cfg;
    const uint32_t now = in->now_s;
    const uint32_t dt = c->stepped ? now - c->last_step_s : 0;
    const bool soil_ok = soil_valid(in->soil_pct);

    out->valve_on = false;
    out->events = 0;
    c->last_step_s = now;
    c->stepped = true;
    c->last_in = *in;

    if (in->day >= 0 && in->day != c->day) {
        c->day = in->day;
        c->liters_today = 0.0f;
    }

    update_alerts(c, in, soil_ok, out);

    if (c->state == IRR_STATE_COOLDOWN && now - c->last_end_s >= cfg->min_interval_s) {
        c->state = IRR_STATE_IDLE;
    }

    switch (c->state) {
    case IRR_STATE_WATERING:
        if (cfg->has_flow_sensor && in->flow_lpm > 0.0f) {
            const float litres = in->flow_lpm * (float)dt / 60.0f;
            c->run_liters += litres;
            c->liters_today += litres;
        }
        if (in->flow_lpm >= cfg->flow_min_lpm) {
            c->low_flow_since_s = now;
        }
        if (c->manual_req_s > 0) { /* new manual request replaces the current run */
            c->run_kind = IRR_RUN_MANUAL;
            c->run_start_s = now;
            c->run_limit_s = c->manual_req_s;
            c->manual_req_s = 0;
        }
        {
            const irr_stop_t why = check_stop(c, in);
            if (why != IRR_STOP_NONE) {
                end_run(c, why, now, out);
            } else {
                out->valve_on = true;
            }
        }
        break;

    case IRR_STATE_IDLE:
    case IRR_STATE_COOLDOWN:
        if (check_leak(c, in, out)) {
            break;
        }
        if (c->manual_req_s > 0) {
            start_run(c, IRR_RUN_MANUAL, c->manual_req_s, now, out);
            c->manual_req_s = 0;
            break;
        }
        c->last_reason = irr_check_auto(c, in);
        if (c->last_reason == IRR_GO) {
            start_run(c, IRR_RUN_AUTO, cfg->max_run_s, now, out);
        }
        break;

    case IRR_STATE_FAULT:
    default:
        break; /* valve stays closed until a person sends CLEAR */
    }

    c->stop_req = false;
}

irr_err_t irr_request_manual(irr_ctl_t *c, uint32_t seconds)
{
    if (c == NULL || seconds == 0 || seconds > c->cfg.max_manual_s) {
        return IRR_E_ARG;
    }
    if (c->state == IRR_STATE_FAULT) {
        return IRR_E_FAULT;
    }
    if (c->batt_low) {
        return IRR_E_BATTERY;
    }
    c->manual_req_s = seconds;
    c->stop_req = false;
    return IRR_OK;
}

void irr_request_stop(irr_ctl_t *c)
{
    c->manual_req_s = 0;
    c->stop_req = true;
}

irr_err_t irr_clear_fault(irr_ctl_t *c)
{
    if (c->state != IRR_STATE_FAULT) {
        return IRR_E_STATE;
    }
    c->state = IRR_STATE_IDLE; /* cooldown still applies via last_end_s */
    c->fault = IRR_FAULT_NONE;
    c->leak_tracking = false;
    return IRR_OK;
}

void irr_set_auto(irr_ctl_t *c, bool enabled)
{
    c->auto_enabled = enabled;
}

irr_err_t irr_set_config(irr_ctl_t *c, const irr_config_t *cfg)
{
    if (!irr_config_valid(cfg)) {
        return IRR_E_ARG;
    }
    c->cfg = *cfg;
    return IRR_OK;
}

float irr_soil_pct_from_raw(int raw, int dry_raw, int wet_raw)
{
    if (dry_raw == wet_raw) {
        return -1.0f;
    }
    const int lo = dry_raw < wet_raw ? dry_raw : wet_raw;
    const int hi = dry_raw < wet_raw ? wet_raw : dry_raw;
    const int margin = (hi - lo) * 15 / 100; /* tolerate small calibration drift */

    if (raw < lo - margin || raw > hi + margin) {
        return -1.0f;
    }
    float pct = (float)(dry_raw - raw) * 100.0f / (float)(dry_raw - wet_raw);
    if (pct < 0.0f) {
        pct = 0.0f;
    } else if (pct > 100.0f) {
        pct = 100.0f;
    }
    return pct;
}

size_t irr_format_status(const irr_ctl_t *c, char *buf, size_t len)
{
    const irr_inputs_t *in = &c->last_in;
    char state[64];
    char soil[8];
    int n;

    if (buf == NULL || len == 0) {
        return 0;
    }

    switch (c->state) {
    case IRR_STATE_WATERING:
        snprintf(state, sizeof(state), "Watering %s %u/%umin",
                 c->run_kind == IRR_RUN_AUTO ? "auto" : "manual",
                 (unsigned)((in->now_s - c->run_start_s) / 60u), (unsigned)(c->run_limit_s / 60u));
        break;
    case IRR_STATE_FAULT:
        snprintf(state, sizeof(state), "FAULT %s - send CLEAR", irr_fault_str(c->fault));
        break;
    case IRR_STATE_IDLE:
    case IRR_STATE_COOLDOWN:
    default:
        if (c->last_reason == IRR_GO) {
            snprintf(state, sizeof(state), "Idle");
        } else {
            snprintf(state, sizeof(state), "Idle (%s)", irr_reason_str(c->last_reason));
        }
        break;
    }

    if (soil_valid(in->soil_pct)) {
        snprintf(soil, sizeof(soil), "%d%%", (int)(in->soil_pct + 0.5f));
    } else {
        snprintf(soil, sizeof(soil), "ERR");
    }

    n = snprintf(buf, len, "%s | Auto %s | Soil %s | Today %dL", state,
                 c->auto_enabled ? "ON" : "OFF", soil, (int)(c->liters_today + 0.5f));
    if (n >= 0 && (size_t)n < len && in->battery_mv > 0) {
        n += snprintf(buf + n, len - (size_t)n, " | Batt %u.%02uV",
                      (unsigned)(in->battery_mv / 1000u), (unsigned)((in->battery_mv % 1000u) / 10u));
    }
    if (n < 0) {
        return 0;
    }
    return (size_t)n < len ? (size_t)n : len - 1;
}

const char *irr_state_str(irr_state_t s)
{
    switch (s) {
    case IRR_STATE_IDLE:     return "idle";
    case IRR_STATE_WATERING: return "watering";
    case IRR_STATE_COOLDOWN: return "cooldown";
    case IRR_STATE_FAULT:    return "fault";
    }
    return "?";
}

const char *irr_fault_str(irr_fault_t f)
{
    switch (f) {
    case IRR_FAULT_NONE:    return "none";
    case IRR_FAULT_NO_FLOW: return "no flow";
    case IRR_FAULT_LEAK:    return "leak";
    }
    return "?";
}

const char *irr_reason_str(irr_reason_t r)
{
    switch (r) {
    case IRR_GO:                 return "go";
    case IRR_SKIP_AUTO_OFF:      return "auto off";
    case IRR_SKIP_FAULT:         return "fault";
    case IRR_SKIP_BUSY:          return "busy";
    case IRR_SKIP_SENSOR:        return "sensor error";
    case IRR_SKIP_WET:           return "soil wet";
    case IRR_SKIP_RAINING:       return "raining";
    case IRR_SKIP_RAIN_FORECAST: return "rain forecast";
    case IRR_SKIP_WINDOW:        return "outside window";
    case IRR_SKIP_COOLDOWN:      return "soaking";
    case IRR_SKIP_BUDGET:        return "daily limit";
    case IRR_SKIP_BATTERY:       return "low battery";
    }
    return "?";
}

const char *irr_stop_str(irr_stop_t s)
{
    switch (s) {
    case IRR_STOP_NONE:    return "-";
    case IRR_STOP_TARGET:  return "soil moist";
    case IRR_STOP_TIME:    return "time limit";
    case IRR_STOP_BUDGET:  return "daily limit";
    case IRR_STOP_RAIN:    return "rain";
    case IRR_STOP_BATTERY: return "low battery";
    case IRR_STOP_USER:    return "stopped by SMS";
    case IRR_STOP_NO_FLOW: return "no flow";
    case IRR_STOP_SENSOR:  return "sensor error";
    }
    return "?";
}
