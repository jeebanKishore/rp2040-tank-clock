# Firmware Guide (Entry-Level B.Tech Edition)

Welcome! This guide explains how the **RP2040 Desktop Tank Clock** firmware works in plain, beginner-friendly language — no prior bare-metal experience required.

---

## 1. Big Picture: What Hardware Are We Talking To?

| Part | Connection | What It Does |
| :--- | :--- | :--- |
| **RP2040 MCU** | Brain | Dual-core ARM Cortex-M0+ chip (no OS, no floating-point unit). |
| **5× MAX7219 LED Matrices** | `SPI0` (fast 1-way serial) | `40×8` pixel monochrome display (5 modules × 8×8 LEDs). |
| **DS3231 RTC** | `I2C0` (2-wire bus) | Keeps exact time/date/temperature even when unplugged (via coin cell). |
| **AT24C32 EEPROM** | `I2C0` (shared bus) | Permanent memory that remembers your alarms, settings, and high scores. |
| **6-Key Resistor Ladder** | `ADC0` (`GP26`) & `ADC2` (`GP28`) | Reads 6 buttons using only 2 pins by measuring different voltages. |
| **Active Buzzer** | `GP8` (via MOSFET) | Plays short clicks, chimes, and progressive alarms. |
| **USB Sense & IP5306** | `GP22` / `GP7` | Detects if USB power is plugged in and keeps battery backup awake. |

---

## 2. Why Two Cores? (Dual-Core Split)

The RP2040 has **two CPU cores** that run at the same time:

- **Core 0 (`src/main.c`) — "The Manager"**
  - Reads the RTC (`DS3231`), saves to EEPROM (`AT24C32`), samples the 2 ADC button pins, checks USB power, listens to the 1 Hz RTC interrupt (`GP23`), plays buzzer patterns (`GP8`), talks to your PC over USB serial, and feeds the **4-second watchdog timer** (which auto-reboots the chip if software ever freezes).
- **Core 1 (`src/ui_engine.c`) — "The Artist"**
  - Owns the `40×8` display (`SPI0`) exclusively. Runs a **120 Hz loop** (every `8.33 ms`) to draw watch faces, smooth animations, scrolling text, arcade games, and ambient shows. When the screen is off on battery, it slows down to **10 Hz** (`100 ms`) to save power.

> **Key idea — Spinlock (`shared_state_t`):**
> Because both cores run simultaneously, they share data through a single struct (`include/shared_state.h`). A hardware **spinlock** acts like a lock on a notebook: Core 1 locks it for a tiny moment, copies the latest time/settings/buttons, and unlocks it immediately so data is never half-updated.

---

## 3. File-by-File Map (All 15 C Source Files)

### Hardware Drivers (Talking directly to chips)
- **`src/keypad_adc.c`** — Reads the 2 analog button pins (`ADC0`, `ADC2`), averages **8 samples** to remove electrical noise, and maps voltage bands to button names (`MENU`, `AUTO`, `DOWN`, `POWER`, `UP`, `INPUT`).
- **`src/power_mgr.c`** — Controls the buzzer (`GP8`), IP5306 keep-alive button (`GP7`), USB power detector (`GP22`), and engineering strap (`GP20`). Forces outputs `LOW` at boot so nothing turns on accidentally.
- **`src/ds3231.c`** — Talks to the `DS3231` clock chip over `I2C0`. Converts between **BCD** (how the chip stores digits) and normal binary, reads temperature in `0.25 °C` steps, and includes a **9-clock bus recovery** trick in case a slave chip gets stuck.
- **`src/max7219.c`** — Drives the `40×8` LED display over `SPI0`. Only sends rows that **actually changed** (row-level dirty flush), packs all 5 modules into one burst transfer, and uses a 256-byte **lookup table (`REV8`)** in SRAM to flip bits instantaneously.

### Fonts & Animation Engines
- **`src/font_bold7x8.c`** — Stores the large `7×8` clock digit bitmaps in 4 selectable styles (`CLASSIC`, `IBM BIOS`, `ARCADE`, `SPECTRUM`) plus `4×5` `A`/`P` letters.
- **`src/font_5x7.c`** — Stores the smaller `5×7` ASCII alphabet for menus, dates, and scrolling text, and trims blank columns so letters sit neatly together (proportional spacing).
- **`src/anim_engine.c`** — Does smooth motion math (**easing curves, tweens, and springs**) using **Q16 fixed-point integers** instead of `float` (because the Cortex-M0+ has no hardware floating-point unit!).
- **`src/odo_engine.c`** — Creates the mechanical rolling-number (odometer) effect when clock digits or menu numbers change, with right-to-left stagger.
- **`src/fx_engine.c`** — Draws 15+ pixel transitions between two digits (`DISSOLVE`, `SPARKLE`, `SPLIT`, `IRIS`, `BLINDS`, `FLIP`, `MATRIX`, `MELT`, `PACMAN`, `TANK`, etc.).

### Storage, Self-Test, Games & Shows
- **`src/settings_store.c`** — Saves your settings, alarms, high scores, outage logs, and special dates to the `AT24C32` EEPROM. Uses **A/B ping-pong slots + CRC16 checksums**: it writes to the backup slot first, so if power dies mid-write, the old slot is still safe!
- **`src/hw_selftest.c`** — Built-in factory test mode (`SETTINGS → HARDWARE TEST`, or hold `GP20` LOW at boot). Tests display, brightness, RTC, EEPROM (saves & restores original bytes so nothing is lost), USB sense, buzzer, and all 6 buttons.
- **`src/mini_games.c`** — Runs 6 playable arcade games on the `40×8` screen (`SNAKE`, `JUMP`, `PONG`, `BREAKOUT`, `SPACE IMPACT`, `DINO RUN`) **plus** an AI player (`mini_games_ai_step()`) so they can run as live ambient demos.
- **`src/ambient_shows.c`** — Runs 79 full-screen 120 Hz visual shows (physics simulations like `LAVA`/`WATER`/`SAND`/`RIPPLES`/`CRADLE`/`STRING`, `SOUND WAVE`, 7 `GRAPH *` math curves, Hindu symbols, `HEART`/`ECG`, `AQUARIUM`, `LUNAR CYCLE`, and AI game demos) using `switch(id)` jump tables.
- **`src/moon_phase.c`** — Pure integer Meeus lunar phase calculator (zero float/RAM) powering `SHOWS → LUNAR CYCLE`, `INFO → MOON` (live 8×8 disc), and the synced 3×3 moon icon on the main clock PM indicator and `VIEW_SKY`.

### The Two Core Loops
- **`src/main.c`** — **Core 0** entry point. Initializes hardware, launches Core 1, polls buttons & USB power, checks Alarm 1/2/3, runs the non-blocking buzzer pattern player, drops CPU speed `125 MHz → 48 MHz` on battery backup, handles USB serial commands (`SYNC`, `STAT`, `TEST`, `AL`, `SYS`, `EVENT`), and feeds the watchdog.
- **`src/ui_engine.c`** — **Core 1** main loop. Manages all screens (8 watch faces, menus, alarm editor with dedicated `AM`/`PM` field, retro USB plug/unplug animations, `PC STATS` live bar-graph dashboard, games, and shows).

---

## 4. Key Embedded Concepts Used (Quick Glossary)

- **BCD (Binary-Coded Decimal):** Stores each decimal digit in 4 bits (e.g., `25` is stored as `0x25` = `0010 0101`).
- **Debouncing:** Real mechanical buttons bounce for ~10–30 ms when pressed. Requiring **6 consecutive identical readings** (`6 × 8.33 ms = 50 ms`) guarantees one press = one action.
- **Zero Heap Allocation:** We never call `malloc()` or `free()`. All arrays have fixed sizes known at compile time, so the clock can never run out of RAM or suffer memory fragmentation after running for months.
- **Watchdog Timer:** A hardware countdown (`4 s`). If software hangs and stops resetting it, the chip automatically reboots to recover.
- **CRC16 Checksum:** A mathematical fingerprint stored beside every EEPROM record. On boot, if the recalculated CRC doesn't match, the firmware knows that slot was corrupted and safely falls back to the other slot.

---

## 5. Build & Flash Cheatsheet

```powershell
# Configure once (generates build/compile_commands.json for IDE Ctrl+Click)
cmake -S . -B build -G Ninja -DPICO_SDK_PATH=C:/Users/jeeba/pico-sdk -DCMAKE_EXPORT_COMPILE_COMMANDS=ON

# Build firmware only
cmake --build build --target tank_clock

# Build + reboot + flash to connected RP2040
.\scripts\flash.ps1 -Target tank_clock
```

For pinout and EEPROM address tables, see [ARCHITECTURE.md](ARCHITECTURE.md).
For bare-metal performance tricks applied to the RP2040, see [RP2040_OPTIMIZATIONS.md](RP2040_OPTIMIZATIONS.md).
