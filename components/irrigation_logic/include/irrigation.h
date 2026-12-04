/**
 * @file irrigation.h
 * @brief Irrigation controller: decides when to water and detects faults.
 *
 * Pure C with no hardware or OS dependencies. The application reads the
 * sensors, calls irr_step() about once a second, and drives the valve/pump
 * from the result. All timing comes from in->now_s, so tests can simulate
 * days in milliseconds.
 *
 *            dry + allowed                 target / time limit / rain ...
 *   IDLE ─────────────────────► WATERING ─────────────────────────────► COOLDOWN
 *    ▲  ▲                          │  no flow                              │
 *    │  └──────────────────────────┼───────── soak time over ──────────────┘
 *    │        CLEAR                ▼
 *    └──────────────────────── FAULT ◄── water flowing while valve closed (leak)
 *
 * Safety rules (they apply to manual runs too):
 *  - Every run has a time limit.
 *  - Low battery stops watering, so the pump can't brown out the ESP32/modem.
 *  - Pump on but no flow (empty tank, blocked pipe, dead pump) -> FAULT,
 *    which a person must clear, so a dry pump isn't restarted over and over.
 *  - Flow while the valve is closed (leak or stuck valve) -> FAULT.
 *
 * Thread safety: none. Use one task, or guard calls with a mutex.
 */
#ifndef IRRIGATION_H
#define IRRIGATION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    IRR_STATE_IDLE = 0,
    IRR_STATE_WATERING,
    IRR_STATE_COOLDOWN, /**< Letting water soak in before the sensor is trusted again. */
    IRR_STATE_FAULT,
} irr_state_t;

typedef enum {
    IRR_FAULT_NONE = 0,
    IRR_FAULT_NO_FLOW,
    IRR_FAULT_LEAK,
} irr_fault_t;

typedef enum {
    IRR_RUN_AUTO = 0,
    IRR_RUN_MANUAL,
} irr_run_t;

/** Why automatic watering did (IRR_GO) or did not start, in check order. */
typedef enum {
    IRR_GO = 0,
    IRR_SKIP_AUTO_OFF,
    IRR_SKIP_FAULT,
    IRR_SKIP_BUSY,          /**< Already watering. */
    IRR_SKIP_SENSOR,        /**< Soil reading invalid. */
    IRR_SKIP_WET,           /**< Soil moisture above the low threshold. */
    IRR_SKIP_RAINING,
    IRR_SKIP_RAIN_FORECAST,
    IRR_SKIP_WINDOW,        /**< Outside the allowed time of day. */
    IRR_SKIP_COOLDOWN,      /**< Last run ended too recently. */
    IRR_SKIP_BUDGET,        /**< Daily water limit reached. */
    IRR_SKIP_BATTERY,
} irr_reason_t;

/** Why the last run ended. */
typedef enum {
    IRR_STOP_NONE = 0,
    IRR_STOP_TARGET,  /**< Soil reached the target moisture. */
    IRR_STOP_TIME,    /**< Run time limit. */
    IRR_STOP_BUDGET,
    IRR_STOP_RAIN,
    IRR_STOP_BATTERY,
    IRR_STOP_USER,
    IRR_STOP_NO_FLOW,
    IRR_STOP_SENSOR,
} irr_stop_t;

/** Events raised by irr_step(), as bit flags; turn them into SMS alerts. */
enum {
    IRR_EVT_STARTED      = 1u << 0,
    IRR_EVT_STOPPED      = 1u << 1,
    IRR_EVT_NO_FLOW      = 1u << 2,
    IRR_EVT_LEAK         = 1u << 3,
    IRR_EVT_SENSOR_FAULT = 1u << 4,
    IRR_EVT_LOW_BATTERY  = 1u << 5,
    IRR_EVT_DRY_TOO_LONG = 1u << 6,
};
#define IRR_EVT_ALL 0x7Fu

typedef enum {
    IRR_OK = 0,
    IRR_E_ARG,
    IRR_E_FAULT,   /**< Fault active: send CLEAR first. */
    IRR_E_BATTERY, /**< Battery too low to run the pump. */
    IRR_E_STATE,   /**< Nothing to do (e.g. CLEAR with no fault). */
} irr_err_t;

typedef struct {
    uint8_t moisture_low_pct;    /**< Auto watering starts below this. */
    uint8_t moisture_target_pct; /**< ...and stops at this (gap = hysteresis). */
    uint32_t max_run_s;          /**< Auto run limit. */
    uint32_t max_manual_s;       /**< Largest allowed manual run. */
    uint32_t min_interval_s;     /**< Soak time between runs. */
    int16_t window_start_min;    /**< Allowed watering window, minutes after midnight. */
    int16_t window_end_min;      /**< start == end means any time; may wrap past midnight. */
    float rain_skip_mm;          /**< Skip if forecast >= this. 0 disables. */
    bool has_flow_sensor;        /**< false = skip flow and leak checks. */
    float flow_min_lpm;          /**< Expected minimum flow while watering. */
    uint32_t flow_grace_s;       /**< Flow may stay low this long (pump priming). */
    float leak_lpm;              /**< Flow above this with the valve closed... */
    uint32_t leak_s;             /**< ...for this long = leak. */
    float daily_budget_l;        /**< Auto watering limit per day. 0 = unlimited. */
    uint16_t batt_low_mv;        /**< Below this: no watering. */
    uint16_t batt_hyst_mv;       /**< Must recover to low + hyst to resume. */
    uint32_t dry_alert_s;        /**< Alert if dry this long without recovering. 0 disables. */
} irr_config_t;

/** One snapshot of the sensors, passed to irr_step(). */
typedef struct {
    uint32_t now_s;           /**< Monotonic seconds. */
    int16_t minute_of_day;    /**< 0..1439 from the RTC, -1 if unknown. */
    int32_t day;              /**< Day number from the RTC (resets daily totals), -1 if unknown. */
    float soil_pct;           /**< 0..100, negative = sensor error. */
    float flow_lpm;           /**< Litres per minute. */
    bool raining;             /**< Rain sensor. */
    float rain_forecast_mm;   /**< Next ~12 h; negative = unknown. */
    uint16_t battery_mv;      /**< 0 = unknown / mains powered. */
} irr_inputs_t;

typedef struct {
    bool valve_on;
    uint32_t events; /**< IRR_EVT_* raised during this step. */
} irr_outputs_t;

/** Controller state. Treat as read-only outside irrigation.c. */
typedef struct {
    irr_config_t cfg;
    bool auto_enabled;
    irr_state_t state;
    irr_fault_t fault;
    irr_run_t run_kind;
    irr_stop_t last_stop;
    irr_reason_t last_reason;
    irr_inputs_t last_in;

    uint32_t run_start_s;
    uint32_t run_limit_s;
    uint32_t last_end_s;
    bool has_run;
    float run_liters;
    float liters_today;
    int32_t day;

    uint32_t last_step_s;
    bool stepped;
    uint32_t low_flow_since_s;
    uint32_t leak_since_s;
    bool leak_tracking;
    uint32_t dry_since_s;
    bool dry_tracking;
    bool dry_alerted;
    bool batt_low;
    bool sensor_bad;

    uint32_t manual_req_s; /**< Pending manual run, handled on the next step. */
    bool stop_req;
} irr_ctl_t;

void irr_config_default(irr_config_t *cfg);
bool irr_config_valid(const irr_config_t *cfg);

/** Initialize with @p cfg (NULL = defaults). Returns false if cfg was invalid (defaults used). */
bool irr_init(irr_ctl_t *c, const irr_config_t *cfg);

/** Run the controller once. Call regularly (about 1 s) with fresh readings. */
void irr_step(irr_ctl_t *c, const irr_inputs_t *in, irr_outputs_t *out);

/** Would automatic watering start now? (Used by irr_step; exposed for status/tests.) */
irr_reason_t irr_check_auto(const irr_ctl_t *c, const irr_inputs_t *in);

/** Ask for a manual run (ignores soil, window, rain and daily limit; not faults or low battery). */
irr_err_t irr_request_manual(irr_ctl_t *c, uint32_t seconds);
void irr_request_stop(irr_ctl_t *c);
irr_err_t irr_clear_fault(irr_ctl_t *c);
void irr_set_auto(irr_ctl_t *c, bool enabled);
irr_err_t irr_set_config(irr_ctl_t *c, const irr_config_t *cfg);

/**
 * Convert a raw capacitive-sensor ADC reading to moisture %.
 * Capacitive sensors read HIGHER when DRY. Calibrate dry_raw in air and
 * wet_raw in water. Returns -1 if the reading is far outside the
 * calibrated range (disconnected or shorted sensor).
 */
float irr_soil_pct_from_raw(int raw, int dry_raw, int wet_raw);

/** One-line status for an SMS reply. */
size_t irr_format_status(const irr_ctl_t *c, char *buf, size_t len);

const char *irr_state_str(irr_state_t s);
const char *irr_fault_str(irr_fault_t f);
const char *irr_reason_str(irr_reason_t r);
const char *irr_stop_str(irr_stop_t s);

#ifdef __cplusplus
}
#endif

#endif /* IRRIGATION_H */
