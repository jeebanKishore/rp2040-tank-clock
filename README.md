# RP2040 Desktop Tank Clock

A custom-built, **UPS-backed dual-core RP2040 desktop clock** featuring a `40×8` dot-matrix display (`5× MAX7219`), high-precision `DS3231` RTC, `AT24C32` EEPROM settings storage, Samsung 6-key resistor-ladder keypad, and bare-metal **C11 / Pico SDK `2.3.1`** firmware—engineered from scratch with zero external Arduino/RTC/display libraries.

Designed for **maximum readability for senior citizens** (bold full-height `7×8` digits, zero abbreviations, smooth auto-scrolling labels, gentle-to-urgent alarm ramp, and a 3-second hold-to-stop progress bar) alongside fault-tolerant embedded architecture.

---

## Key Engineering Highlights

- **Dual-Core Fault-Tolerant Design (RP2040):** Strict hardware bus partitioning—**Core 0** exclusively owns `I2C0`, power supervision, alarms, buzzer, and the `4 s` hardware watchdog; **Core 1** exclusively owns `10 MHz` `SPI0` rendering, `ADC0`/`ADC2` keypad scanning, and the UI state machine.
- **Hands-Free Robustness:** Hardware watchdog fed only when Core 1's heartbeat advances, bounded `I2C0` timeouts with **9-clock `SCL` bus recovery**, periodic `MAX7219` register refreshes against EMI glitches, static allocation (zero runtime `malloc`), and CRC16-protected EEPROM persistence.
- **Zero-Glitch Analog Keypad:** Multi-sample ADC averaging, `3`-sample consecutive debounce, and a calibrated `2001–2999` hysteresis deadband eliminating RC release bounce on a 6-button resistor ladder.
- **Custom UPS Power Architecture:** `STPS20H100CT` dual Schottky OR-ing between external USB 5 V and an `IP5306` + 18650 boost stage, buffered by `4× 560 µF` (`2,240 µF`) Nichicon solid-state capacitors.
- **Built-In Factory Engineering Mode:** Standalone on-device `HARDWARE TEST` (accessible via `SETTINGS` or grounding `GP20` at boot) showing reset cause, brightness levels `00–15`, live RTC tick/temperature/`OSF`, non-destructive EEPROM R/W test, USB 5 V sense, buzzer, and keypad raw ADC + deviation—no PC required.
- **Clean 10 MHz Signal Integrity:** Shielded SATA cabling drives the 5-module `MAX7219` chain at its datasheet maximum (`10 MHz`, `~64 µs` per full `40×8` frame), enabling 30–40 FPS sub-pixel animations and hardware brightness breathing.

---

## Dual-Core Architecture

```mermaid
flowchart LR
    subgraph C0["Core 0 — Supervisor & System"]
        RTC["DS3231 + AT24C32 (I2C0, 100 kHz)"]
        PWR["GP22 USB Sense & GP7 IP5306 Keep-Alive"]
        ALM["Alarm Engine + 4-Stage Buzzer (GP8)"]
        WDT["4s Hardware Watchdog"]
    end

    SH["shared_state_t (Hardware Spinlock)"]

    subgraph C1["Core 1 — Display & Input"]
        DISP["5x MAX7219 40x8 (SPI0, 10 MHz)"]
        KEY["6-Key ADC Ladder (ADC0 GP26 / ADC2 GP28)"]
        UI["Nokia-Style Menu, Timer, Games & Shows"]
    end

    C0 <--> SH <--> C1
```

---

## Features & UX

- **Main Clock View (`40×8`):**
  - **Module `[0]` Status Panel:** Animated AC sine-wave (`USB IN`) or static full-battery icon (`ON BATTERY`), `A`/`P` indicator (`12H` default, `24H` toggleable), and `AL1`/`AL2` armed/ringing indicators.
  - **Modules `[1..4]`:** Thick `7×8` digits with **ease-in / ease-out vertical slide-up transitions** and a **1 Hz human *lub-dub* heartbeat** on the 8-dot colon (USB mode only).
- **Smart Battery Power-Save (`GP22`):** On mains loss, immediately locks brightness to `0x01`, stops all animations, puts all 5 `MAX7219` drivers into hardware shutdown after `4 s`, and wakes only on keypad press (`5 s` peek) or an active alarm. Fires `IP5306 KEY` keep-alive pulses (`100 ms` every `20 s`) only while on battery.
- **Alarms & Chimes:** Two independent alarms (`DAILY`, `WEEKDAYS`, `WEEKENDS`, `ONCE` with auto-disable), daytime hourly chime (`07:00–22:00`), **4-stage progressive buzzer ramp** (gentle → urgent, `3 min` auto-stop), any-key `5 min` snooze with floating `Z z Z` animation, and **3-second `POWER` hold** with a 40-column progress bar to dismiss.
- **Nokia-Style Menu (`MENU` / `UP` / `DOWN` / `INPUT` / `AUTO` / `POWER`):**
  - `ALARMS` (`ALARM 1`, `ALARM 2`, `HOURLY CHIME`)
  - `TIMER` & `STOPWATCH`
  - `GAMES` (`SNAKE`, `JUMP`, `PONG`, `BREAKOUT`, `SPACE IMPACT`, `DINO RUN`)
  - `SHOWS` (35 animations incl. `FIRE`, `MATRIX`, `LANGTON ANT`, `MAZE`, `SORTING`)
  - Odometer roll engine for clock digits (`DIGIT FX`: `ODOMETER`), menus, editors, and timer; brightness cap for shows/games; optional ultra-dim night mode
  - 15 extra clock-digit transitions + `SHUFFLE` + `HOUR SPECIAL` (`src/fx_engine.c`) with live preview in `DIGIT FX`
  - `INFO` (Full weekday/month/year scrolling date, `TEMP XX.XC`, `USB IN` / `ON BATTERY`)
  - `SETTINGS` (`SET TIME`, `SET DATE`, `FORMAT`, `BRIGHTNESS`, `SOUND`, `HARDWARE TEST`)
- **Quick Home Shortcuts:** `AUTO` steps brightness `+1` on press / `+3` on hold (`1..15`) with a sliding `7×8` HUD, level bar, and deferred `AT24C32` save (`SAVED` banner). `POWER` toggles display sleep/wake.

---

## Hardware Summary

| Subsystem | Components |
| :--- | :--- |
| **MCU** | Pro Micro-style RP2040 clone (`4 MB` Winbond `25Q32JVIQ`, `BOOT` + `RESET`) |
| **Display** | `5× MAX7219` `8×8` dot-matrix modules (`40×8`), `SPI0` @ `10 MHz` |
| **RTC / NVM** | `DS3231` (`0x68`) + `AT24C32` EEPROM (`0x57`), `I2C0` @ `100 kHz` |
| **Power / UPS** | 18650 Li-ion + 1S BMS + `IP5306` + `STPS20H100CT` OR-ing + `4× 560 µF` solid-state caps |
| **I/O Stages** | `Q1` (`IP5306 KEY`, `GP7`), `Q2` (active buzzer, `GP8`), `Q4` (USB 5 V sense, `GP22`) |
| **Keypad** | 6-key Samsung resistor ladder on `GP26` (`ADC0`) and `GP28` (`ADC2`) |

---

## Build & Flash

Requires **Pico SDK `2.3.1`**, **CMake**, **Ninja**, **Python 3**, and **Arm GNU Toolchain (`arm-none-eabi-gcc`)**.

```powershell
# Configure & build
cmake -B build -G Ninja
cmake --build build --target tank_clock

# Hands-free build + reboot + flash (no BOOT button needed after first flash)
.\scripts\flash.ps1 -Target tank_clock
```

*(First-time flash on a blank board: hold `BOOT`, plug in USB-C, and run `.\scripts\flash.ps1 -Target tank_clock`.)*

---

## Documentation

- [ARCHITECTURE.md](ARCHITECTURE.md) — Detailed pinout, measured ADC thresholds, dual-core design, and file map.
- [REVIEW_CHECKLIST.md](REVIEW_CHECKLIST.md) — Embedded audit checklist and known review points.
- `CODE_BUNDLE_CORE.md` & `CODE_BUNDLE_UI.md` — Single-file verbatim source bundles for offline/external review.
