/**
 * @file irr_commands.c
 * @brief SMS commands and alert texts for the irrigation controller.
 */
#include "irr_commands.h"

#include <stdio.h>
#include <string.h>

/* "H:MM" or "HH:MM" -> minutes after midnight. */
static bool parse_hhmm(const char *s, size_t len, int16_t *minutes)
{
    char buf[6];
    uint32_t h, m;

    if (len < 4 || len > 5) {
        return false;
    }
    memcpy(buf, s, len);
    buf[len] = '\0';
    char *colon = strchr(buf, ':');
    if (colon == NULL || strlen(colon + 1) != 2) {
        return false;
    }
    *colon = '\0';
    if (!sms_cmd_parse_uint(buf, 0, 23, &h) || !sms_cmd_parse_uint(colon + 1, 0, 59, &m)) {
        return false;
    }
    *minutes = (int16_t)(h * 60u + m);
    return true;
}

static void fmt_hhmm(int16_t minutes, char out[6])
{
    const unsigned m = (unsigned)minutes % 1440u; /* never negative, always HH:MM */
    snprintf(out, 6, "%02u:%02u", (m / 60u) % 24u, m % 60u);
}

size_t irr_format_config(const irr_config_t *cfg, char *buf, size_t len)
{
    char win[16];
    char budget[16];

    if (cfg->window_start_min == cfg->window_end_min) {
        snprintf(win, sizeof(win), "any");
    } else {
        char a[6], b[6];
        fmt_hhmm(cfg->window_start_min, a);
        fmt_hhmm(cfg->window_end_min, b);
        snprintf(win, sizeof(win), "%s-%s", a, b);
    }
    if (cfg->daily_budget_l > 0.0f) {
        snprintf(budget, sizeof(budget), "%dL", (int)(cfg->daily_budget_l + 0.5f));
    } else {
        snprintf(budget, sizeof(budget), "none");
    }
    const int n = snprintf(buf, len, "Thresh %u-%u%% Win %s Max %um Soak %um Budget %s",
                           (unsigned)cfg->moisture_low_pct, (unsigned)cfg->moisture_target_pct, win,
                           (unsigned)(cfg->max_run_s / 60u), (unsigned)(cfg->min_interval_s / 60u), budget);
    if (n < 0 || len == 0) {
        return 0;
    }
    return (size_t)n < len ? (size_t)n : len - 1;
}

/* ---------------------------------------------------------------- handlers */

static irr_ctl_t *ctl_of(void *user)
{
    return ((irr_cmd_ctx_t *)user)->ctl;
}

static bool cmd_status(int argc, char *argv[], char *reply, size_t len, void *user)
{
    (void)argc;
    (void)argv;
    irr_format_status(ctl_of(user), reply, len);
    return true;
}

static bool cmd_water(int argc, char *argv[], char *reply, size_t len, void *user)
{
    irr_ctl_t *c = ctl_of(user);
    const uint32_t max_min = c->cfg.max_manual_s / 60u;
    uint32_t minutes;
    (void)argc;

    if (!sms_cmd_parse_uint(argv[0], 1, max_min, &minutes)) {
        snprintf(reply, len, "ERR minutes must be 1-%u", (unsigned)max_min);
        return false;
    }
    switch (irr_request_manual(c, minutes * 60u)) {
    case IRR_OK:
        snprintf(reply, len, "OK watering %u min", (unsigned)minutes);
        return true;
    case IRR_E_FAULT:
        snprintf(reply, len, "ERR fault: %s. Fix it, then send CLEAR", irr_fault_str(c->fault));
        return false;
    case IRR_E_BATTERY:
        snprintf(reply, len, "ERR battery too low to run the pump");
        return false;
    default:
        snprintf(reply, len, "ERR cannot water now");
        return false;
    }
}

static bool cmd_stop(int argc, char *argv[], char *reply, size_t len, void *user)
{
    (void)argc;
    (void)argv;
    irr_ctl_t *c = ctl_of(user);
    const bool was_running = (c->state == IRR_STATE_WATERING) || (c->manual_req_s > 0);
    irr_request_stop(c);
    snprintf(reply, len, was_running ? "OK stopping" : "OK (was not watering)");
    return true;
}

static bool cmd_auto(int argc, char *argv[], char *reply, size_t len, void *user)
{
    (void)argc;
    irr_cmd_ctx_t *ctx = user;
    if (sms_cmd_streq_ci(argv[0], "ON")) {
        irr_set_auto(ctx->ctl, true);
    } else if (sms_cmd_streq_ci(argv[0], "OFF")) {
        irr_set_auto(ctx->ctl, false);
    } else {
        snprintf(reply, len, "ERR usage: AUTO ON|OFF");
        return false;
    }
    ctx->config_dirty = true;
    snprintf(reply, len, "OK auto %s", ctx->ctl->auto_enabled ? "ON" : "OFF");
    return true;
}

static bool cmd_clear(int argc, char *argv[], char *reply, size_t len, void *user)
{
    (void)argc;
    (void)argv;
    if (irr_clear_fault(ctl_of(user)) != IRR_OK) {
        snprintf(reply, len, "OK no fault to clear");
    } else {
        snprintf(reply, len, "OK fault cleared");
    }
    return true;
}

static bool cmd_config(int argc, char *argv[], char *reply, size_t len, void *user)
{
    (void)argc;
    (void)argv;
    irr_format_config(&ctl_of(user)->cfg, reply, len);
    return true;
}

static bool cmd_set(int argc, char *argv[], char *reply, size_t len, void *user)
{
    irr_cmd_ctx_t *ctx = user;
    irr_config_t cfg = ctx->ctl->cfg;
    const char *what = argv[0];
    uint32_t a, b;
    bool ok = false;

    if (sms_cmd_streq_ci(what, "THRESH")) {
        ok = argc == 3 && sms_cmd_parse_uint(argv[1], 1, 99, &a) && sms_cmd_parse_uint(argv[2], 2, 100, &b) && a < b;
        if (ok) {
            cfg.moisture_low_pct = (uint8_t)a;
            cfg.moisture_target_pct = (uint8_t)b;
        } else {
            snprintf(reply, len, "ERR use SET THRESH <low> <target>, low < target, e.g. SET THRESH 30 45");
        }
    } else if (sms_cmd_streq_ci(what, "WINDOW")) {
        const char *dash = argc == 2 ? strchr(argv[1], '-') : NULL;
        if (argc == 2 && sms_cmd_streq_ci(argv[1], "ANY")) {
            cfg.window_start_min = cfg.window_end_min = 0;
            ok = true;
        } else if (dash != NULL) {
            ok = parse_hhmm(argv[1], (size_t)(dash - argv[1]), &cfg.window_start_min) &&
                 parse_hhmm(dash + 1, strlen(dash + 1), &cfg.window_end_min) &&
                 cfg.window_start_min != cfg.window_end_min;
        }
        if (!ok) {
            snprintf(reply, len, "ERR use SET WINDOW 05:00-09:00 or SET WINDOW ANY");
        }
    } else if (sms_cmd_streq_ci(what, "MAX")) {
        ok = argc == 2 && sms_cmd_parse_uint(argv[1], 1, 180, &a);
        if (ok) {
            cfg.max_run_s = a * 60u;
        } else {
            snprintf(reply, len, "ERR use SET MAX <1-180 minutes>");
        }
    } else if (sms_cmd_streq_ci(what, "SOAK")) {
        ok = argc == 2 && sms_cmd_parse_uint(argv[1], 0, 1440, &a);
        if (ok) {
            cfg.min_interval_s = a * 60u;
        } else {
            snprintf(reply, len, "ERR use SET SOAK <0-1440 minutes>");
        }
    } else if (sms_cmd_streq_ci(what, "BUDGET")) {
        ok = argc == 2 && sms_cmd_parse_uint(argv[1], 0, 100000, &a);
        if (ok) {
            cfg.daily_budget_l = (float)a;
        } else {
            snprintf(reply, len, "ERR use SET BUDGET <litres>, 0 = no limit");
        }
    } else {
        snprintf(reply, len, "ERR SET THRESH|WINDOW|MAX|SOAK|BUDGET");
    }

    if (!ok) {
        return false;
    }
    if (irr_set_config(ctx->ctl, &cfg) != IRR_OK) {
        snprintf(reply, len, "ERR invalid setting");
        return false;
    }
    ctx->config_dirty = true;

    char summary[SMS_CMD_MAX_TEXT];
    irr_format_config(&ctx->ctl->cfg, summary, sizeof(summary));
    snprintf(reply, len, "OK %s", summary);
    return true;
}

const sms_cmd_def_t irr_cmd_table[] = {
    {"STATUS", 0, 0, false, cmd_status, "STATUS"},
    {"WATER", 1, 1, false, cmd_water, "WATER <minutes>"},
    {"STOP", 0, 0, false, cmd_stop, "STOP"},
    {"AUTO", 1, 1, false, cmd_auto, "AUTO ON|OFF"},
    {"CLEAR", 0, 0, false, cmd_clear, "CLEAR"},
    {"CONFIG", 0, 0, false, cmd_config, "CONFIG"},
    {"SET", 2, 3, false, cmd_set, "SET THRESH <low> <target> | WINDOW <HH:MM-HH:MM>|ANY | MAX <min> | SOAK <min> | BUDGET <L>"},
};
const size_t irr_cmd_count = sizeof(irr_cmd_table) / sizeof(irr_cmd_table[0]);

/* ------------------------------------------------------------------ alerts */

size_t irr_format_alert(const irr_ctl_t *c, uint32_t event, char *buf, size_t len)
{
    const irr_inputs_t *in = &c->last_in;
    const int soil = (int)(in->soil_pct + 0.5f);
    int n;

    if (buf == NULL || len == 0) {
        return 0;
    }
    switch (event) {
    case IRR_EVT_STARTED:
        n = snprintf(buf, len, "Watering started (%s, max %u min). Soil %d%%",
                     c->run_kind == IRR_RUN_AUTO ? "auto" : "manual",
                     (unsigned)(c->run_limit_s / 60u), soil);
        break;
    case IRR_EVT_STOPPED:
        n = snprintf(buf, len, "Watering done: %s. Used %dL, today %dL. Soil %d%%",
                     irr_stop_str(c->last_stop), (int)(c->run_liters + 0.5f),
                     (int)(c->liters_today + 0.5f), soil);
        break;
    case IRR_EVT_NO_FLOW:
        n = snprintf(buf, len, "ALERT: pump on but no water flow. Check tank, pipe and pump, "
                               "then send CLEAR");
        break;
    case IRR_EVT_LEAK:
        n = snprintf(buf, len, "ALERT: water flowing with the valve closed (leak or stuck valve). "
                               "Fix it, then send CLEAR");
        break;
    case IRR_EVT_SENSOR_FAULT:
        n = snprintf(buf, len, "ALERT: soil sensor error. Auto watering paused. Check the sensor cable");
        break;
    case IRR_EVT_LOW_BATTERY:
        n = snprintf(buf, len, "ALERT: battery low (%u.%02uV). Watering paused until it recharges",
                     (unsigned)(in->battery_mv / 1000u), (unsigned)((in->battery_mv % 1000u) / 10u));
        break;
    case IRR_EVT_DRY_TOO_LONG:
        n = snprintf(buf, len, "ALERT: soil dry (%d%%) for over %u h. Not watering because: %s",
                     soil, (unsigned)(c->cfg.dry_alert_s / 3600u), irr_reason_str(irr_check_auto(c, in)));
        break;
    default:
        buf[0] = '\0';
        return 0;
    }
    if (n < 0) {
        buf[0] = '\0';
        return 0;
    }
    return (size_t)n < len ? (size_t)n : len - 1;
}
