/**
 * @file irr_commands.h
 * @brief SMS commands and alert texts for the irrigation controller.
 *
 * Commands (send HELP for the list, HELP <CMD> for usage):
 *   STATUS                         current state, soil, water used, battery
 *   WATER <minutes>                manual run (ignores soil/window/rain)
 *   STOP                           stop watering now
 *   AUTO ON|OFF                    enable/disable automatic watering
 *   CLEAR                          clear a no-flow/leak fault after fixing it
 *   CONFIG                         show settings
 *   SET THRESH <low> <target>      moisture %, e.g. SET THRESH 30 45
 *   SET WINDOW <HH:MM-HH:MM>|ANY    allowed watering time
 *   SET MAX <minutes>              auto run limit
 *   SET SOAK <minutes>             minimum time between runs
 *   SET BUDGET <litres>            daily auto limit (0 = unlimited)
 */
#ifndef IRR_COMMANDS_H
#define IRR_COMMANDS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "irrigation.h"
#include "sms_cmd.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Pass a pointer to this as sms_cmd_ctx_t.user. */
typedef struct {
    irr_ctl_t *ctl;
    bool config_dirty; /**< Set when SET changes the config: save it to flash, then clear it. */
} irr_cmd_ctx_t;

extern const sms_cmd_def_t irr_cmd_table[];
extern const size_t irr_cmd_count;

/** Short settings summary, e.g. "Thresh 30-45% Win 05:00-09:00 Max 20m Soak 120m Budget 200L". */
size_t irr_format_config(const irr_config_t *cfg, char *buf, size_t len);

/** SMS text for ONE event bit (IRR_EVT_*). Returns 0 for unknown bits. */
size_t irr_format_alert(const irr_ctl_t *c, uint32_t event, char *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* IRR_COMMANDS_H */
