# RP2040 Desktop Tank Clock

A custom-built, **UPS-backed dual-core RP2040 desktop clock** featuring a `40×8` dot-matrix display (`5× MAX7219`), high-precision `DS3231` RTC, `AT24C32` EEPROM storage, Samsung 6-key resistor-ladder keypad, and bare-metal **C11 / Pico SDK `2.3.1`** firmware—written from scratch with zero external Arduino/RTC/display libraries.

Designed for **maximum readability for senior citizens** (bold `7×8` digits, full-form strings, Nokia ping-pong scrolling, gentle-to-urgent alarm ramp, and hold-to-confirm safety bars) alongside fault-tolerant embedded architecture.

---

## Key Engineering Highlights

- **Clean Dual-Core Partitioning (RP2040):**
  - **Core 0** owns all inputs & admin: `I2C0` (`DS3231` + `AT24C32`), `ADC0`/`ADC2` keypad sampling, `GP7` (`IP5306`), `GP8` buzzer sequencer, `GP22` USB sense, `GP23` 1 Hz SQW/alarm IRQ, USB CLI, and `4 s` watchdog.
  - **Core 1** owns `10 MHz` `SPI0` rendering at **120 Hz** (10 Hz when display is off) with row-level dirty flushing, 10-byte burst transfers, SRAM-resident hot paths (`__not_in_flash_func`), and a 256-byte `REV8` bit-reverse LUT.
- **Zero-Glitch Persistence & Power:** Four A/B ping-pong CRC16 EEPROM partitions (`TKC4`, `TKX1`, `TKT1`, `TKG1`) plus an 8-slot Special Events table (`EVT1`), dynamic `48 MHz ↔ 125 MHz` `sysclk` scaling on battery backup, and `STPS20H100CT` + `2,240 µF` solid-state UPS rail buffering.
- **Per-Key Tactile Audio & Long-Press Feedback:** Distinct rhythmic signatures on the active buzzer (`UP` double-pip, `DOWN` single tap, `MENU`/`INPUT`/`AUTO`/`POWER`, and triple-chirp + brightness pulse on long-press).
- **Built-In Factory Engineering Mode:** Standalone `HARDWARE TEST` (via `SETTINGS` or grounding `GP20` at boot) with live RTC/temp/`OSF`, non-destructive EEPROM R/W check, brightness `00–15` sweep, USB sense, buzzer, and raw keypad ADC readouts.

---

## Dual-Core Architecture

```mermaid
flowchart LR
    subgraph C0["Core 0 — Inputs, Admin & System"]
        RTC["DS3231 + AT24C32 (I2C0, 100 kHz)"]
        KEY["6-Key ADC Ladder (ADC0 GP26 / ADC2 GP28)"]
        PWR["GP22 USB Sense & GP7 IP5306 Keep-Alive"]
        ALM["Alarms (1/2/3) + Buzzer Sequencer (GP8)"]
        WDT["4s Watchdog + USB CLI"]
    end

    SH["shared_state_t (Spinlock, offsetof snapshot)"]

    subgraph C1["Core 1 — Display & UI (120 Hz)"]
        DISP["5x MAX7219 40x8 (SPI0, 10 MHz, Row-Dirty)"]
        UI["Menus, FX, Fonts, 11 Games & 79 Shows"]
    end

    C0 <--> SH <--> C1
```

---

## Bare-Metal RP2040 Optimizations

The RP2040's dual **ARM Cortex-M0+** cores lack an FPU and hardware divider (`UDIV`). All 7 optimizations below are implemented with **zero heap allocation**, strict dual-core bus ownership, and hardware-only `REG_INTENSITY` control (full log in [RP2040_OPTIMIZATIONS.md](RP2040_OPTIMIZATIONS.md)):

| # | Optimization | Why | How | Result |
| :--- | :--- | :--- | :--- | :--- |
| 1 | **Row-Level Dirty Flushing + 10-Byte Burst SPI** (`src/max7219.c`) | Changing 1 pixel (colon blink, `BOUNCE`) re-sent all 8 rows × 5 modules (80 B) via 40 separate 2-byte `spi_write_blocking()` calls. | Compare each row against `s_last_fb[][]`; skip clean rows and pack each dirty row into a single 10-byte burst `[REG_DIGIT0+r, bits] × 5`. | **50–85% less `SPI0` traffic** on ticks, scrolling & games; lower EMI and more 120 Hz headroom. |
| 2 | **Intensity-Only Cache Invalidation** (`src/max7219.c`) | The 10 s safety refresh cleared both `s_intens_valid` and `s_fb_valid`, forcing a full 8-row rewrite even when pixels didn't change. | Clear only `s_intens_valid = false` inside `max7219_refresh_registers_per_mod()` (keep full invalidation on init and after self-test). | Eliminates unnecessary full-frame SPI bursts every 10 s. |
| 3 | **Eliminate Non-Power-of-Two `/` & `%` in Hot Loops** (`src/ambient_shows.c`, `src/keypad_adc.c`) | Cortex-M0+ has no `UDIV` instruction; every `/` or `%` calls `__aeabi_idiv` (~20–40 cycles). | Replaced `SINE_32[...] * 5 / 7` with a `SCALE_7_TO_5[8]` LUT, used wrapping phase counters instead of `% N`, and kept `ADC_AVG_SAMPLES = 8` (bit-shift). | Faster 120 Hz show frames and deterministic ADC averaging. |
| 4 | **256-Byte `REV8` Bit-Reverse LUT** (`src/max7219.c`) | `bit_reverse8()` ran ~12 shift/mask/OR ops on every byte sent over `SPI0` (`MAX7219_MIRROR_X == 1`). | Replaced bitwise loop with a 256-byte `REV8[256]` SRAM lookup table (`__not_in_flash("max7219_rev8")`). | Single-instruction bit reversal on every dirty row flush. |
| 5 | **Dynamic `sysclk` Scaling & 10 Hz Sleep Poll** (`src/main.c`, `include/app_config.h`) | Staying at full `125 MHz` with 50 ms UI polling wastes power during battery backup. | Drop `sysclk` from `125 MHz → 48 MHz` on `USB → Battery` (re-locking `i2c_set_baudrate()`), restore on USB return, and raise `APP_SLEEP_FRAME_US` to `100 ms` (10 Hz). | Significantly lower active power draw and longer UPS runtime on outages. |
| 6 | **Slim Spinlock Snapshot (`offsetof`)** (`src/ui_engine.c`) | Copying the entire `shared_state_t` (including write-only `cmd_q[8]`) 120×/s inflated spinlock critical sections. | Copy only `offsetof(shared_state_t, core1_heartbeat)` under `spin_lock_blocking()` every 8.3 ms frame. | Shorter lock hold time and less `memcpy` overhead at 120 Hz. |
| 7 | **SRAM-Resident Hot Paths** (`src/max7219.c`, `src/main.c`) | XIP QSPI flash cache misses introduce jitter on time-critical SPI transfers and 1 Hz RTC interrupts. | Marked `gp23_irq_cb()` and `max7219_flush()` with `__not_in_flash_func(...)` and placed `REV8` in SRAM. | Zero flash cache-miss jitter on the `GP23` 1 Hz SQW edge and SPI flushes. |

---

## Features & UX

- **Main Clock View (`40×8`):**
  - **Module `[0]`:** AC sine-wave (`USB IN`) / battery icon (`ON BATTERY`, blinks at `0.5 Hz` if `cum_bat_min >= 180`), `A`/`P` (`12H` default), `AL1`/`AL2` badges, and row-5 background timer bar.
  - **Modules `[1..4]`:** Switchable clock faces (`Bold 7×8`, `HH:MM:SS`, `HH:MM + Temp`), **1 Hz *lub-dub* heartbeat colon**, and **15+ transition FX** (incl. `ODOMETER`, `ROLL`, `DROP`, `RAIN`, `WIPE`, `SHUFFLE`).
- **Unified `SETTINGS → FONT` Selector:** Applies to both `7×8` clock digits and `5×7` UI/scrolling alphabets (`CLASSIC`, `IBM BIOS`, `ARCADE`, `SPECTRUM`).
- **Indoor Brightness & `SMART CLOCK`:** `0 = AUTO` (`0x00`/`0x01`/`0x02`/`0x01`), manual `1..16` → hardware `0x00..0x0F`, boot-time saved brightness init (zero flash on reboot). `SMART ON` enables night zero-motion mode, thin `5×7` anti-burn-in night face, circadian auto-dim, softer `Module [0]`, and pre-alarm visual sunrise. `SMART OFF` runs uniform brightness and full animations 24/7 on USB. Battery mode always locks to `0x00` power-save.
- **Alarms:** `ALARM 1`, `ALARM 2` (`DAILY`/`WEEKDAYS`/`WEEKENDS`/`ONCE`), software `ALARM 3` (`ALT DAY`/`WEEKLY`/`ALT WEEK`/`MONTHLY`, `GENTLE` any-key dismiss or `LOUD`), daytime hourly chime, 4-stage progressive ramp, floating `Z z Z` snooze, and 3 s `POWER` hold progress bar.
- **11 Playable Arcade Games:** `SNAKE`, `JUMP`, `PONG`, `BREAKOUT`, `SPACE IMPACT`, `DINO RUN`, `CAR RACE`, `TETRIS`, `TANK BATTLE`, `GAP FILL`, `FROGGER` with EEPROM high scores (`TKG1`) and session-best replay protection.
- **79 Ambient Shows (`AUTO` = 45 s Shuffle):** Ambient, anime, Hindu symbols, physics simulations (`LAVA`, `WATER`, `SAND`, 2D wave `RIPPLES`, rigid-body `CRADLE`, `ORBIT`, 1D wave `STRING`, `SOUND WAVE`), 7 math function plotters (`GRAPH SIN`, `GRAPH COS`, `GRAPH TAN`, `GRAPH LOG`, `GRAPH EXP`, `GRAPH X^2`, `GRAPH SINC`), `HORIZON`, single-LED `BOUNCE`, colliding `HEART`, `ECG`, `FIRE`, `MATRIX`, `MAZE`, `SORTING`, `AQUARIUM`, `LUNAR CYCLE`, and **AI auto-play demos** (`AI SNAKE`, `AI JUMP`, `AI PONG`, `AI SPACE`, `AI DINO`, `BREAKOUT`, `AI RACE`, `AI TETRIS`, `AI TANK`, `AI GAP`, `AI FROGGER`).
- **Live Lunar Engine & `SKY` View (`src/moon_phase.c`):** Pure integer Meeus lunar phase calculation powering `INFO → MOON` (live 8×8 disc + `%` + age), `SHOWS → LUNAR CYCLE`, synced 3×3 moon icon on the main clock PM indicator (with animated `+`/`×` sun for AM, `APP_AMPM_ICON`), and **`VIEW_SKY`** (`INPUT` tap or `MENU → SKY`: compact bust tracking sun/moon across a parabolic arc with evening-to-night stars and dynamic per-module brightness). Clock taps: `DOWN`=`DATE`, `UP`=`TEMP`, `INPUT`=`SKY`.
- **Selective & Factory Reset:** `SETTINGS → RESET` (`RESET SETTINGS`, `RESET ALARMS`, `RESET SCORES`, `RESET TELEMETRY`, `FACTORY RESET`) guarded by a **2-second `INPUT` hold** progress bar; never clears DS3231 time/date.

---

## Build & Flash

```powershell
# Clean configure & build (with compile_commands.json for IDE Ctrl+Click)
cmake -S . -B build -G Ninja -DPICO_SDK_PATH=C:/Users/jeeba/pico-sdk -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build --target tank_clock

# Hands-free build + reboot + flash
.\scripts\flash.ps1 -Target tank_clock
```

---

## Documentation

- [ARCHITECTURE.md](ARCHITECTURE.md) — Pinout, dual-core ownership, EEPROM partition map, and file map.
- [REVIEW_CHECKLIST.md](REVIEW_CHECKLIST.md) — Embedded audit checklist and resolved items.
- [RP2040_OPTIMIZATIONS.md](RP2040_OPTIMIZATIONS.md) — Completed bare-metal RP2040 optimization log (#1–#7 all Done).
- `CODE_BUNDLE_CORE.md` & `CODE_BUNDLE_UI.md` — Verbatim source bundles for offline/external review.

## Future Enhancements

### On-Device Calendar / Event & Birthday Reminders
Builds directly on the existing `MAX_SPECIAL_EVENTS = 8` EEPROM slots (`special_event_t`: `month`, `day`, `show_id`, `label[16]`) and `event_load()` / `event_save()` / `event_delete()` helpers in `src/settings_store.h` (already exposed via USB-C CLI `EVENT ADD/LIST/DEL` and `docs/CLOCK_CONSOLE.html`).

- **Menu Entry:** Add `EVENTS` to `TOP_MENU` (or nested under `MENU → ALARMS`).
- **Slot Browser (`VIEW_SUB_EVENTS`):** Browse slots `1..8` showing `"1 12-25 XMAS"` or `"3 EMPTY"` with `UP`/`DOWN` (odometer roll), `INPUT` to edit/create, `MENU`/`POWER` to go back.
- **Event Editor (`VIEW_EDIT_EVENT`):**
  1. **Action** *(occupied slots only)*: `EDIT` / `DELETE`.
  2. **Date (`MM-DD`):** Odometer-rolled month (`01..12`) and day (`01..31`, clamped to month length).
  3. **Show Theme (`show_id`):** Pick the linked celebration show (`FIREWORKS`, `HEART`, `DIYA`, `LANTERNS`, `SNOWFALL`, etc.).
  4. **Message (max 15 chars):**
     - Quick presets first: `CUSTOM`, `BIRTHDAY`, `ANNIV`, `PARTY`, `MEETING`, `TRIP`, `PAYDAY`.
     - Manual character editor: 6–7 char sliding window with blinking row-7 cursor (`UP`/`DOWN` cycles `A–Z`, `0–9`, space, `-`, `!`, `OK`; `INPUT` accepts & advances; `AUTO` backspaces; `MENU` hold `1 s` finishes; `POWER` cancels).
  5. **Save:** Core 1 dispatches `CORE_CMD_SAVE_EVENT` / `CORE_CMD_DEL_EVENT` to Core 0 (never touching I²C directly) → `SAVED`.
- **On-Day Display Behavior:**
  - Periodic daytime banner scroll on Clock Home (USB only, suppressed during Smart Night window) + optional corner indicator dot.
  - Optional morning celebration chime + ~30 s playback of the linked `show_id`.
  - Optional `INFO` countdown (`"TODAY: BDAY MOM"` / `"NEXT 12-25 XMAS 3D"`).
- **Open Decisions:** Keep `MAX_SPECIAL_EVENTS = 8` vs. expand; yearly `MM-DD` only vs. one-time dated events; top-level `MENU → EVENTS` vs. under `MENU → ALARMS`.
