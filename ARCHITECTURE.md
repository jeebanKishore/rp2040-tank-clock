# RP2040 Desktop Tank Clock — Architecture & Hardware Brief

**Status:** Phase 2.4 Dual-Core Firmware live and running on v2 perfboard hardware (`dev` branch).  
**Toolchain:** Pico SDK `2.3.1`, CMake, Ninja, `arm-none-eabi-gcc 14.2.1` (C11, static allocation, `-Wall -Wextra -Werror=implicit-function-declaration`).  
**Flash target:** Pro Micro-style RP2040 clone, **4 MB** Winbond `25Q32JVIQ` (`boards/promicro_rp2040_4mb.h`, `PICO_FLASH_SIZE_BYTES = 4 * 1024 * 1024`).

---

## 1. Verified Hardware Baseline & Pinout

| GPIO | Function | Electrical / Measured Details |
| :--- | :--- | :--- |
| **`GP2`** | `SPI0 SCK` → MAX7219 `CLK` | **10 MHz** verified clean over shielded SATA cable |
| **`GP3`** | `SPI0 TX` → MAX7219 `DIN` | Daisy-chained across 5× 8×8 modules (`40×8` = 320 LEDs) |
| **`GP5`** | `SPI0 CSn` (SW controlled) | Held LOW across all 5× 16-bit transfers per row |
| **`GP7`** | Out → `Q1` (2N7002) → `IP5306 KEY` | Active-HIGH gate pulls `KEY` LOW; forced LOW at boot |
| **`GP8`** | Out → `Q2` (2N7002) → Active buzzer | Active-HIGH gate; forced LOW at boot |
| **`GP13`** | `I2C0 SCL` → DS3231 / AT24C32 | 100 kHz, bounded 10 ms timeout + 9-clock bus recovery |
| **`GP16`** | `I2C0 SDA` → DS3231 / AT24C32 | `0x68` (`DS3231`) & `0x57` (`AT24C32` EEPROM) verified |
| **`GP20`** | In → Diag/ENG strap | Internal pull-up; LOW at boot runs `hw_selftest_run()` |
| **`GP22`** | In → `Q4` USB 5 V sense | **Inverted:** `0` = `USB_PRESENT` (`USB IN`), `1` = `USB_ABSENT` (`ON BATTERY`) |
| **`GP23`** | In → DS3231 `SQW/INT` | Open-drain active-LOW, internal pull-up enabled as fallback |
| **`GP26`** | `ADC0` → Keypad `KEY1` | `MENU` (`~26–32`), `AUTO` (`~556–619`), `DOWN` (`~1272–1387`), `IDLE` (`~3630–4090`) |
| **`GP28`** | `ADC2` → Keypad `KEY2` | `POWER` (`~23–29`), `UP` (`~554–618`), `INPUT` (`~1270–1377`), `IDLE` (`~3630–4090`) |

- **Display orientation (verified on v2 HW):** `MAX7219_MIRROR_X = 1`, `MAX7219_FLIP_Y = 1`, `MAX7219_REVERSE_CHAIN = 0` (`Module[0]` leftmost .. `Module[4]` rightmost).
- **Power bus:** `STPS20H100CT` dual Schottky OR-ing into star `5 V` rail with `4× 560 µF` (`2,240 µF`) Nichicon solid-state capacitors.
- **Keypad debounce:** 8-sample ADC averaging, `3`-sample consecutive stability, and `2001–2999` hysteresis deadband to eliminate RC release glitches.

---

## 2. Dual-Core Fault-Tolerant Architecture

Strict bus ownership ensures zero bus contention:

- **Core 0 (`src/main.c`) — Supervisor & System**
  - Exclusively owns **`I2C0`** (`DS3231` 19-byte burst read + 9-clock recovery, `AT24C32` atomic A/B ping-pong `TKC4` settings at `0x0000`/`0x0020`).
  - Dual-mode **`GP23` (`SQW/INT`)** falling-edge IRQ: `1 Hz SQW` quartz-locked colon/rollover on USB (1.5 s poll fallback) ↔ hardware `INT` alarm wake on battery.
  - Non-blocking **`add_alarm_in_ms()` multi-signature `GP8` buzzer sequencer** (`8 ms` tick, `16 ms` back, double-tap confirm, twin-pip chime, timer done) + 4-stage progressive alarm ramp.
  - Non-blocking **USB CDC CLI** (`SYNC YYYY-MM-DD HH:MM:SS`, `STAT`, `TEST`).
  - Owns hardware **watchdog** (`4 s` timeout); fed only when Core 1's `core1_heartbeat` advances (or `core1_pause_wd` is set during blocking `hw_selftest_run()`).
  - Debounces `GP22` USB 5 V sense (`~30 ms`).
  - Manages **`GP7` (`IP5306 KEY`)**: idle LOW on USB; single `100 ms` pulse on `USB_ABSENT` transition + every `20 s` while on battery.
  - Manages **`GP8` buzzer**: non-blocking key click (`15 ms`), daytime hourly chime (`07:00–22:00`, `40 ms`), and **4-stage progressive alarm ramp** (`0–20 s` gentle → `20–45 s` double → `45–90 s` triple → `90–180 s` urgent, auto-stop at `3 min`).
  - Evaluates Alarm 1 & Alarm 2 (`DAILY`, `WEEKDAYS`, `WEEKENDS`, `ONCE` with auto-disable + EEPROM save) and 5-minute snooze.

- **Core 1 (`src/ui_engine.c`) — Display (`SPI0`) & Keypad (`ADC0`/`ADC2`)**
  - Exclusively owns **`SPI0`** (`MAX7219` at `10 MHz`, periodic register refresh every `10 s` against EMI glitches) and **`ADC0`/`ADC2`**.
  - **Module `[0]` (`8×8` status):** Top-left = AC sine-wave animation (`USB IN`) / static full battery (`ON BATTERY`); Top-right = `A`/`P` (12H default); Bottom = `AL1` / `AL2`.
  - **Modules `[1..4]`:** Full-height `7×8` thick digits with **ease-in / ease-out vertical slide-up digit transitions** (USB mode only) and **1 Hz human *lub-dub* heartbeat** on the 8-dot colon across `[2|3]`.
  - **Battery power-save:** Immediately locks brightness to `0x01`, disables animations, puts MAX7219 in hardware shutdown after `4 s`, and wakes only on keypad press (`5 s` peek) or active alarm.
  - **Alarm UX:** Any non-`POWER` key snoozes `5 min` with floating `Z z Z` animation; holding `POWER` for `3 s` displays a full-width 40-column progress bar to stop the alarm (`ALARM OFF`).
  - **Nokia-style menu:** `ALARMS`, `TIMER`, `STOPWATCH`, `GAMES` (`SNAKE`, `JUMP`, `PONG`, `BREAKOUT`, `SPACE IMPACT`, `DINO RUN`), `SHOWS` (35 animations including anime & Hindu symbols), `INFO` (full weekday/month/year date, `TEMP XX.XC`, `USB IN`/`ON BATTERY`), `SETTINGS` (incl. `HARDWARE TEST`).

- **Inter-core sync (`include/shared_state.h`):** Static `shared_state_t` guarded by a hardware `spin_lock_t`.

---

## 3. Repository File Map

| Path | Responsibility |
| :--- | :--- |
| `CMakeLists.txt` | Single `tank_clock` target, `stdio_usb` enabled |
| `boards/promicro_rp2040_4mb.h` | Custom 4 MB RP2040 board definition |
| `scripts/flash.ps1` | Hands-free build + `picotool` / `RPI-RP2` auto-flash |
| `include/config.h` | Pinout, SPI/I2C speeds, orientation, ADC thresholds |
| `include/app_config.h` | All timing & behavioral constants |
| `include/strings.h` | Centralized UI strings |
| `include/shared_state.h` | Core 0 ↔ Core 1 shared state & command definitions |
| `src/main.c` | Core 0 supervisor, watchdog, alarms, buzzer, IP5306 |
| `src/ui_engine.c/.h` | Core 1 UI state machine, rendering, keypad polling |
| `src/max7219.c/.h` | 10 MHz SPI0 MAX7219 driver |
| `src/ds3231.c/.h` | I2C0 DS3231 driver + 9-clock bus recovery |
| `src/settings_store.c/.h` | AT24C32 CRC16 persistent settings (`TKC3` at `0x0000`) |
| `src/keypad_adc.c/.h` | ADC0/ADC2 sampling, deadband & IRL key decoder |
| `src/power_mgr.c/.h` | Safe GPIO init, USB sense, diag strap, pulse helpers |
| `src/font_bold7x8.c/.h` | Thick `7×8` clock digits & `4×5` `A`/`P` badges |
| `src/font_5x7.c/.h` | Full ASCII `5×7` font (A–Z, a–z, 0–9, punctuation) |
| `src/mini_games.c/.h` | `SNAKE`, `JUMP`, `PONG`, `BREAKOUT`, `SPACE IMPACT`, `DINO RUN` non-blocking game loops |
| `src/ambient_shows.c/.h` | 35 animations (ambient, anime, Hindu symbols, fire, matrix, ant, maze, sort) |
| `src/anim_engine.c/.h` | Q16 tween/easing engine, ANIM SPEED, DIGIT FX |
| `src/odo_engine.c/.h` | Reusable odometer-style vertical-roll engine (clock, menus, editors, timer; tap-origin release guard, intensity cap, ultra-dim PWM, TKC4 preserved) |
| `src/fx_engine.c/.h` | 15 PowerPoint-style digit FX + SHUFFLE (16) + HOUR SPECIAL (17), packed in `clock_face` bits 3..7 (bits 0..2 = face) |
| `src/hw_selftest.c/.h` | Standalone Engineering / Factory Self-Test mode |
