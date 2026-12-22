# External AI Code Review Checklist — RP2040 Desktop Tank Clock

Use this document alongside [ARCHITECTURE.md](ARCHITECTURE.md) when asking an external AI agent to audit this repository.

---

## Suggested Prompt for Reviewers

> Review the RP2040 C11 dual-core firmware in this repository using `ARCHITECTURE.md` and `REVIEW_CHECKLIST.md`. Focus on real bugs, concurrency hazards, edge cases, hardware safety, and maintainability improvements. Prioritize high-impact findings with exact file paths, line numbers, and minimal targeted fixes.

---

## 1. Dual-Core Concurrency & Watchdog Safety
- [x] resolved — `CORE_CMD_*` queue upgraded to 8-slot spinlock ring buffer (`cmd_q[8]`) with dedicated `pending_cue` slot.
- [x] resolved — `hw_selftest_run()` guarded by `core1_req_bus_yield` / `core0_bus_yielded` handshake so Core 0 pauses `I2C0`, `ADC0/2`, `GP7`, and `GP8` during factory self-test.
- [x] resolved — `ADC0`/`ADC2` keypad sampling moved to Core 0 (`adc_key1_raw`/`adc_key2_raw`); Core 1 exclusively owns `SPI0`.
- [x] resolved — Core 1 snapshot copies only `offsetof(shared_state_t, core1_heartbeat)` (skips `cmd_q[8]`).
- [ ] Verify `gp23_irq_cb()` (`__not_in_flash_func`) and every read/write to `shared_state_t` (`src/main.c`, `src/ui_engine.c`) remain properly protected by `g_lock`.

## 2. Hardware, Power & Electrical Safety
- [x] resolved — `GP7` (`IP5306 KEY`) and `GP8` (`buzzer`) are forced LOW immediately on boot before peripheral init.
- [x] resolved — Battery mode locks MAX7219 intensity to `0x00` (`1/32` duty), disables animations, lowers `sysclk` to `48 MHz`, and enters hardware shutdown after `4 s`.
- [x] resolved — Disabled `REG_SHUTDOWN` software PWM (`APP_ULTRADIM_DUTY_Q4` removed) to prevent Row-0 banding and shimmer.
- [x] resolved — `max7219_set_intensity_cap(0x0Fu)` reset at start of `run_selftest_with_yield()` so CLI `TEST` sweeps full `00..15`.
- [ ] Verify dynamic `sysclk` scaling (`48 MHz ↔ 125 MHz` on `USB ↔ Battery`) cleanly re-locks `I2C0`/`SPI0`/`ADC` dividers on real hardware.

## 3. Logic, Edge Cases & Timekeeping
- [x] resolved — `VIEW_EDIT_DATE` leap-year `days_in_month()` and Sakamoto `dow` calculation implemented.
- [x] resolved — `AT24C32` 32-byte page safety enforced via `_Static_assert(sizeof(...) <= 32)` on `TKC4`, `TKX1`, `TKT1`, `TKG1`, and `EVT1`.
- [x] resolved — `game_session_best` preserves best score across replays before exiting `VIEW_PLAY_GAME`.
- [x] resolved — `CORE_CMD_SET_TIME` / `CORE_CMD_SET_DATE` set `next_rtc_ms = now_ms;` for immediate battery refresh.
- [x] resolved — Boot-time saved brightness init (`max7219_init(init_b)`) eliminates boot brightness jump; `STAT` reports `BRT=<saved>(HW=<0..15>)`.
- [ ] Check `uint32_t` millisecond wraparound safety (`(int32_t)(a - b) >= 0`) across `main.c`, `ui_engine.c`, `mini_games.c`, and `ambient_shows.c`.
- [ ] Check `ONCE` alarm + `SNOOZE` interaction in `src/main.c`.

## 4. Code Quality & Maintainability
- [x] resolved — Zero compiler warnings under `-Wall -Wextra -Werror=implicit-function-declaration`.
- [x] resolved — Removed unused `#include "max7219.h"` in `src/main.c`, dead bring-up helpers in `src/max7219.c`, and `APP_ULTRADIM_DUTY_Q4` dead block.
- [x] resolved — Converted `ambient_shows_start()` / `ambient_shows_step()` to `switch (id)` jump tables.
- [x] resolved — Added pure-integer Meeus `src/moon_phase.c/.h`, `SHOW_MOON` (44 shows total), `INFO → MOON` page 5, synced 3×3 moon icon on clock PM & `VIEW_SKY` (with `APP_AMPM_ICON` guard), and split clock taps (`DOWN`=`DATE`, `UP`=`TEMP`, `INPUT`=`SKY`).
- [ ] Consider breaking up `ui_engine_run()` into table-driven menus or per-view helper functions for easier future maintenance.
- [ ] Confirm zero dynamic heap allocation (`malloc`/`calloc`/`realloc`/`free`) across all `src/*.c`.
