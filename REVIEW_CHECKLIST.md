# External AI Code Review Checklist — RP2040 Desktop Tank Clock

Use this document alongside [ARCHITECTURE.md](ARCHITECTURE.md) when asking an external AI agent to audit this repository.

---

## Suggested Prompt for Reviewers

> Review the RP2040 C11 dual-core firmware in this repository using `ARCHITECTURE.md` and `REVIEW_CHECKLIST.md`. Focus on real bugs, concurrency hazards, edge cases, hardware safety, and maintainability improvements. Prioritize high-impact findings with exact file paths, line numbers, and minimal targeted fixes.

---

## 1. Dual-Core Concurrency & Watchdog Safety
- [ ] Verify every read/write to `shared_state_t` (`src/main.c`, `src/ui_engine.c`) is properly protected by `g_lock` (`spin_lock_blocking` / `spin_unlock`).
- [x] resolved — Check whether `CORE_CMD_*` single-slot command passing can drop a command if Core 1 emits two commands within Core 0's `20 ms` tick (e.g., `KEY_CHIRP` followed immediately by `SAVE_SETTINGS`).
- [ ] Check `core1_pause_wd` behavior during `hw_selftest_run()` — could Core 1 hang indefinitely while `core1_pause_wd == true`, defeating the hardware watchdog?
- [ ] Confirm `I2C0` is touched **only** on Core 0 and `SPI0` + `ADC0`/`ADC2` are touched **only** on Core 1 (check `hw_selftest_run()` called from Core 1! **Known audit point:** `hw_selftest_run()` calls `ds3231_read_state()` and `i2c_write_timeout_us()` on Core 1 while Core 0 may also poll `I2C0`!).

## 2. Hardware, Power & Electrical Safety
- [ ] Confirm `GP7` (`IP5306 KEY`) and `GP8` (`buzzer`) are forced LOW immediately on boot before any peripheral init.
- [ ] Verify `GP7` keep-alive pulses only fire when `USB_ABSENT` and are spaced safely (`20 s`) to avoid IP5306 double-click power-off.
- [ ] Verify battery mode locks MAX7219 intensity to `0x01`, disables animations, and enters hardware shutdown after `4 s`.
- [ ] Check `ds3231_read_state()` and `rtc_i2c_recover()` for bounded timeouts and safe bus recovery without hanging Core 0.

## 3. Logic, Edge Cases & Timekeeping
- [ ] Check `uint32_t` millisecond wraparound safety (`(int32_t)(a - b) >= 0`) across `main.c`, `ui_engine.c`, `mini_games.c`, and `ambient_shows.c`.
- [x] resolved — Check `VIEW_EDIT_DATE`: days per month (e.g., Feb 28/29, Apr 30) and day-of-week (`dow`) calculation — currently `ds3231_set_date(p1, p2, p3, 1)` hardcodes `dow = 1` (Sunday)!
- [ ] Check `ONCE` alarm + `SNOOZE` interaction in `src/main.c` (auto-disable happens when alarm triggers; snooze still fires once and clears cleanly).
- [ ] Check `settings_store.c`: `AT24C32` 32-byte page write boundary safety (verify `sizeof(eeprom_record_t) <= 32` at compile time with `_Static_assert`!).
- [ ] Check `VIEW_INFO` scroll reset when cycling between full date, temperature, and power status strings.
- [ ] Check `snprintf` buffer sizes for all dynamic formatted strings.

## 4. Code Quality & Maintainability
- [ ] Verify zero compiler warnings under `-Wall -Wextra -Werror=implicit-function-declaration`.
- [ ] Identify remaining hardcoded constants or strings that should move into `include/app_config.h` or `include/strings.h`.
- [ ] Identify overly long functions (especially `ui_engine_run()`) that would benefit from table-driven menus or clean per-view helper functions.
- [ ] Check static RAM usage and confirm no unintended dynamic allocation (`malloc`).
