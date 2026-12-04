# Smart Irrigation — ESP32 + GSM

[![Host tests](https://github.com/aigichana/smart-irrigation/actions/workflows/host-tests.yml/badge.svg)](https://github.com/aigichana/smart-irrigation/actions/workflows/host-tests.yml)

Waters crops automatically based on soil moisture, rain and time of day,
and lets the farmer check and control it by SMS. It's built for rural Kenya,
where SMS reaches more people than the internet does and a basic phone is enough.

| Part | Status |
|---|---|
| Irrigation logic (state machine, safety rules, SMS commands) | Done and unit-tested |
| GSM modem driver (SIM800-class) | Done and unit-tested |
| ESP32 application (FreeRTOS tasks, sensors, flash storage) | Next |

## How it decides

```
            dry + allowed                 target / time limit / rain ...
  IDLE ─────────────────────► WATERING ─────────────────────────────► COOLDOWN
   ▲  ▲                          │  no flow                              │
   │  └──────────────────────────┼───────── soak time over ──────────────┘
   │        CLEAR                ▼
   └──────────────────────── FAULT ◄── water flowing while valve closed (leak)
```

Automatic watering starts only when **all** of these hold: auto is on, no
fault, the soil sensor works, the soil is below the low threshold, it isn't
raining and no rain is forecast, the time is inside the watering window,
the soak time since the last run has passed, today's water budget isn't used
up, and the battery is OK.

**Safety rules (they apply to manual runs too):**
- Every run has a time limit.
- Low battery stops the pump, so it can't brown out the ESP32 and modem.
- Pump on but no water flow (empty tank, blocked pipe) is a fault. The
  valve stays closed until someone sends `CLEAR`, so a dry pump is never
  restarted again and again.
- Water flowing while the valve is closed (a leak or stuck valve) is a fault.

## SMS commands

| Command | Effect |
|---|---|
| `STATUS` | State, soil moisture, water used today, battery |
| `WATER <min>` | Manual run (ignores soil, time window and rain) |
| `STOP` | Stop watering |
| `AUTO ON` / `AUTO OFF` | Enable/disable automatic watering |
| `CLEAR` | Clear a no-flow or leak fault after fixing it |
| `CONFIG` | Show settings |
| `SET THRESH <low> <target>` | Moisture thresholds, e.g. `SET THRESH 30 45` |
| `SET WINDOW 05:00-09:00` / `SET WINDOW ANY` | Allowed watering time |
| `SET MAX <min>` / `SET SOAK <min>` / `SET BUDGET <L>` | Run limit, time between runs, daily litres |
| `HELP` | List commands |

Only numbers on the allowed list are answered; unknown numbers get no reply.

## Layout

```
components/
  irrigation_logic/  Watering state machine, SMS commands, alert texts (pure C)
  gsm_modem/         AT-command driver for SIM800-class modems
    src/             Pure C - runs in PC tests
    port/esp32/      The only ESP32-specific part (UART + reset pin)
  sms_cmd/           SMS command parser: whitelist, PIN, lockout
host_tests/          Unity tests that run on a PC, with a scripted fake modem
scripts/             run_host_tests.ps1
docs/                ESP-IDF setup
```

## Design choices

- **Hardware behind interfaces.** The logic takes sensor readings in and
  gives valve commands and alerts out. The modem driver talks to hardware only
  through `gsm_port_t`. Everything except the thin ESP32 layer runs in PC tests.
- **Simulated time.** All timing comes from the inputs, so tests run days of
  watering cycles in milliseconds.
- **The modem never loses a message.** "New SMS" notices that arrive during
  another command are queued. An SMS whose text is "OK" can't confuse the
  parser. A modem that stops responding is reset and reconfigured.

## Running the tests (no hardware needed)

Requires CMake, Ninja and GCC.

```powershell
./scripts/run_host_tests.ps1
```

```
test_sms_cmd       18 tests  OK
test_at_parser      8 tests  OK
test_gsm_modem     22 tests  OK
test_irrigation    30 tests  OK
test_irr_commands  12 tests  OK
```

## Building for the ESP32

See [docs/setup-esp-idf.md](docs/setup-esp-idf.md). Requires ESP-IDF v5.3+.
