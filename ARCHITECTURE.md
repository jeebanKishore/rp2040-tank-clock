# RP2040 Desktop Tank Clock — Architecture & Hardware Brief

**Status:** Phase 2.9+ Dual-Core Firmware live on v2 perfboard hardware (`dev` branch).  
**Toolchain:** Pico SDK `2.3.1`, CMake, Ninja, `arm-none-eabi-gcc 15.2.1` (C11, zero heap allocation, `-Wall -Wextra -Werror=implicit-function-declaration`).  
**Flash target:** Pro Micro-style RP2040 clone, **4 MB** Winbond `25Q32JVIQ` (`boards/promicro_rp2040_4mb.h`, `PICO_FLASH_SIZE_BYTES = 4 * 1024 * 1024`).

---

## 1. Verified Hardware Baseline & Pinout

| GPIO | Function | Electrical / Measured Details |
| :--- | :--- | :--- |
| **`GP2`** | `SPI0 SCK` → MAX7219 `CLK` | **10 MHz** verified clean over shielded SATA cable |
| **`GP3`** | `SPI0 TX` → MAX7219 `DIN` | Daisy-chained across 5× 8×8 modules (`40×8` = 320 LEDs) |
| **`GP5`** | `SPI0 CSn` (SW controlled) | Held LOW across all 5× 16-bit transfers per dirty row |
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
- **Keypad debounce:** 8-sample ADC averaging (`sum >> 3`), `6`-sample consecutive stability at 120 Hz (`~50 ms`), and `2001–2999` hysteresis deadband.

---

## 2. Dual-Core Fault-Tolerant Architecture

Strict bus ownership ensures zero contention:

- **Core 0 (`src/main.c`) — Inputs, Admin & System**
  - Exclusively owns **`I2C0`** (`DS3231` 19-byte burst read + 9-clock recovery + aging drift trim, `AT24C32` A/B ping-pong stores).
  - Exclusively owns **`ADC0`/`ADC2`** keypad sampling (`GP26`/`GP28`), publishing `adc_key1_raw` / `adc_key2_raw` to Core 1 (paused during `core1_req_bus_yield` self-test handshake).
  - Dual-mode **`GP23` (`SQW/INT`)** falling-edge IRQ (`__not_in_flash_func`): `1 Hz SQW` quartz-locked colon/rollover on USB ↔ hardware `INT` alarm wake on battery.
  - Non-blocking **`add_alarm_in_ms()` multi-signature `GP8` buzzer sequencer** with distinct per-key tactile cues (`UP` double-pip, `DOWN` single tap, `MENU`/`INPUT`/`AUTO`/`POWER`, triple-chirp long-press) + 4-stage progressive alarm ramp + gentle software **Alarm 3**.
  - **Dynamic `sysclk` scaling:** Drops to `48 MHz` on `USB → Battery` and restores `125 MHz` on `Battery → USB` (re-locking `I2C0` baudrate).
  - Non-blocking **USB CDC CLI:** `SYNC YYYY-MM-DD HH:MM:SS` (auto drift trim ≥7 d), `STAT` (incl. `BRT=<saved>(HW=<0..15>)`, `OUTAGE=<min> BAT=<min>`), `TEST`, `EVENT ADD/LIST/DEL`.
  - Manages **`GP7` (`IP5306 KEY`)**: idle LOW on USB; single `100 ms` pulse on `USB_ABSENT` transition + every `20 s` on battery.
  - Owns hardware **watchdog** (`4 s` timeout); fed only when Core 1's `core1_heartbeat` advances (or bus is yielded for self-test).

- **Core 1 (`src/ui_engine.c`) — Display (`SPI0`) & UI Engine**
  - Exclusively owns **`SPI0`** (`5× MAX7219` at `10 MHz`, **120 Hz** fixed-timestep loop, **10 Hz** while display is off).
  - **SPI optimizations:** Row-level dirty flushing, 10-byte burst transfers per dirty row, 256-byte SRAM `REV8` bit-reverse LUT, `__not_in_flash_func(max7219_flush)`, intensity-only cache invalidation on 10 s refresh, and boot-time saved brightness init.
  - **Inter-core snapshot:** Copies only `offsetof(shared_state_t, core1_heartbeat)` under `spin_lock_blocking()`, skipping `cmd_q[8]`.
  - **Brightness:** `0 = AUTO` (`NIGHT=0x00, DAWN=0x01, DAY=0x02, EVE=0x01`), manual `1..16` → hardware `0x00..0x0F`, battery locked to `0x00` (`1/32` duty).
  - **Unified `SETTINGS → FONT` selector:** Switches both `7×8` clock digits and `5×7` UI alphabets between `CLASSIC`, `IBM BIOS`, `ARCADE`, and `SPECTRUM`.
  - **5-Zone Per-Module Intensity:** Softer `Module [0]` on USB clock view (when `SMART CLOCK` is `ON`), uniform across all 5 modules when `SMART OFF` and on every screen/show/game transition, plus spatial sweeps across ambient shows & arcade impact flashes.
  - **Nokia-style Menu & UX:** `ALARMS` (`ALARM 1/2/3`, `HOURLY CHIME`), `TIMER` (plus 1-touch Quick Timer w/ Mod `[0]` bar), `STOPWATCH`, `GAMES` (11 playable), `SHOWS` (**79** shows incl. `HEART`, `ECG`, `AQUARIUM`, `LUNAR CYCLE`, `SOUND WAVE`, 7 `GRAPH *` math curves, 2D wave `RIPPLES`, rigid-body `CRADLE`, 1D wave `STRING`, and 10 AI auto-play games + `BREAKOUT` with `AUTO` 45 s shuffle), `INFO` (5 pages: `DATE`, `TEMP`, `ALARMS`, `POWER`, `MOON`), `SKY` (compact bust + sun/moon parabolic arc w/ progressive night stars & per-module brightness), `SETTINGS` (incl. `DESK LOCK`, `TEMP CAL`, `SMART CLOCK`, `ANIM SPEED`, `DIGIT FX`, `FONT`, `RESET` w/ 2 s hold bar, `HARDWARE TEST`). Clock taps: `DOWN`=`DATE`, `UP`=`TEMP`, `INPUT`=`SKY`.

---

## 3. AT24C32 4 KB EEPROM Partition Map (32-Byte Pages)

| Address | Page(s) | Magic | Purpose |
| :--- | :--- | :--- | :--- |
| `0x0000` / `0x0020` | 2 (A/B) | `TKC4` | Core settings (`clock_settings_t`: format, brightness `0..16`, `AL1`/`AL2`, sound, chime, `snake_hi`) |
| `0x0040` / `0x0060` | 2 (A/B) | `TKX1` | Extended config (`ext_settings_t`: `AL3`, `temp_offset_q2`, `desk_lock`, `clock_face`+`fx_ext`, `smart_mode`, `anim_cfg` w/ speed/fx/font) |
| `0x0080` / `0x00A0` | 2 (A/B) | `TKT1` | Telemetry log (`last_outage_min`, `cum_bat_min`, `last_sync_epoch_s`) |
| `0x00C0` / `0x00E0` | 2 (A/B) | `TKG1` | Game high scores (`breakout_hi`, `space_hi`, `dino_hi`, `jump_hi`, `pong_hi`) |
| `0x0100..0x01FF` | 8 | `EVT1` | Special Dates Table (8 slots × 32 B: `MM-DD`, `show_id`, `label[16]`, CRC16) |
| `0x0FF0` | 1 | — | Factory `HARDWARE TEST` non-destructive scratchpad |

---

## 4. Repository File Map

| Path | Responsibility |
| :--- | :--- |
| `CMakeLists.txt` | Single `tank_clock` target (15 C sources), `stdio_usb` enabled |
| `boards/promicro_rp2040_4mb.h` | Custom 4 MB RP2040 board definition |
| `scripts/flash.ps1` | Hands-free build + `picotool` / `RPI-RP2` auto-flash |
| `include/config.h` | Pinout, SPI/I2C speeds, orientation, ADC thresholds |
| `include/app_config.h` | All timing & behavioral constants |
| `include/strings.h` | Centralized UI strings |
| `include/shared_state.h` | Core 0 ↔ Core 1 shared state, commands, reset masks, audio cues |
| `src/main.c` | Core 0 supervisor, ADC keypad, watchdog, alarms, buzzer, IP5306, USB CLI |
| `src/ui_engine.c/.h` | Core 1 120 Hz UI state machine & rendering |
| `src/max7219.c/.h` | 10 MHz SPI0 MAX7219 driver (row-dirty flush, burst, `REV8`, 5-zone intensity) |
| `src/ds3231.c/.h` | I2C0 DS3231 driver + 9-clock recovery + aging drift trim |
| `src/settings_store.c/.h` | AT24C32 A/B ping-pong CRC16 stores (`TKC4`, `TKX1`, `TKT1`, `TKG1`, `EVT1`) |
| `src/keypad_adc.c/.h` | ADC0/ADC2 sampling, deadband & IRL key decoder |
| `src/power_mgr.c/.h` | Safe GPIO init, USB sense, diag strap, pulse helpers |
| `src/font_bold7x8.c/.h` | 4 switchable `7×8` clock digit fonts (`CLASSIC`, `IBM BIOS`, `ARCADE`, `SPECTRUM`) |
| `src/font_5x7.c/.h` | Proportional `5×7` ASCII font with matching retro style overrides |
| `src/mini_games.c/.h` | 6 playable games + `mini_games_ai_step()` auto-play controller |
| `src/ambient_shows.c/.h` | 79 shows with `switch (id)` jump tables (`HEART`, `ECG`, `AQUARIUM`, `LUNAR CYCLE`, `SOUND WAVE`, `GRAPH *` math curves, physics, AI demos) |
| `src/moon_phase.c/.h` | Zero-float integer Meeus lunar phase engine (`moon_phase_q8`, `moon_illum_pct`, `moon_phase_name`, 8×8 disc) |
| `src/anim_engine.c/.h` | Zero-float Q16 tween/easing/spring engine + global `ANIM SPEED` |
| `src/odo_engine.c/.h` | Reusable odometer-style vertical-roll engine |
| `src/fx_engine.c/.h` | 15 digit transition FX + `SHUFFLE` + `HOUR SPECIAL` |
| `src/hw_selftest.c/.h` | Standalone Engineering / Factory Self-Test mode |
