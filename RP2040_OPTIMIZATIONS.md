# Bare-Metal RP2040 Optimizations — Backlog

Review and implement **one item per chat** as desired. All items target the dual-core **ARM Cortex-M0+ (133 MHz, no FPU, no hardware `UDIV`)** while preserving the project's non-negotiable invariants (zero heap, strict dual-core bus ownership, hardware `REG_INTENSITY` only).

---

## Status Overview

| # | Optimization | Area | Risk | Impact | Status |
| :--- | :--- | :--- | :--- | :--- | :--- |
| 1 | Row-level dirty flushing + 10-byte burst SPI | `src/max7219.c` | Low | High | Done |
| 2 | Intensity-only cache invalidation on 10 s refresh | `src/max7219.c` | Low | Medium | Pending |
| 3 | Eliminate non-power-of-two `/` and `%` in hot loops | `src/ambient_shows.c`, `src/keypad_adc.c` | Low | Medium | Pending |
| 4 | 256-byte `bit_reverse8()` LUT | `src/max7219.c` | Low | Low–Med | Pending |
| 5 | Dynamic sysclk scaling & longer battery sleep | `src/main.c`, `include/app_config.h` | Medium | High (battery) | Pending |
| 6 | Split `shared_state_t` snapshot from `cmd_q[]` | `include/shared_state.h`, `src/ui_engine.c` | Low–Med | Low–Med | Pending |
| 7 | Place hot SPI / IRQ paths in SRAM (`__not_in_flash_func`) | `src/max7219.c`, `src/main.c` | Low | Low (jitter) | Pending |

---

## 1. Row-Level Dirty Flushing + 10-Byte Burst SPI
- **File:** `src/max7219.c` (`max7219_flush`)
- **Current:** Changing even 1 pixel (blinking colon, single-LED `BOUNCE`) re-sends all 8 rows × 5 modules = 80 bytes over `SPI0`, via 40 separate 2-byte `spi_write_blocking()` calls.
- **Proposed:**
  - Compare each row independently (`bool dirty = false; for (m) if (s_last_fb[m][src_row] != fb[m][src_row]) dirty = true;`).
  - Skip unchanged rows.
  - For each dirty row, pack all 5 modules' `[REG_DIGIT0 + row, bits]` pairs into a single `uint8_t pkt[MAX7219_NUM_MODULES * 2]` and send with **one** `spi_write_blocking()` call.
- **Expected Win:** 50–85% less SPI traffic during clock ticks, scrolling, and games; lower EMI and slightly faster 120 Hz loop headroom.

---

## 2. Intensity-Only Cache Invalidation on 10 s Refresh
- **File:** `src/max7219.c` (`max7219_refresh_registers_per_mod`)
- **Current:** Calls `max7219_invalidate_cache()`, clearing *both* `s_intens_valid` and `s_fb_valid`, forcing a full 8-row rewrite every 10 seconds even when the image didn't change.
- **Proposed:** Add `s_intens_valid = false;` directly in `max7219_refresh_registers_per_mod()` instead of clearing `s_fb_valid` (keep full invalidation in `max7219_init()` and after `hw_selftest_run()`).
- **Expected Win:** Eliminates unnecessary periodic full-frame SPI bursts every 10 s (note: if full EMI row recovery is desired, keep full invalidation).

---

## 3. Eliminate Non-Power-of-Two `/` and `%` in Hot Loops
- **Files:** `src/ambient_shows.c`, `src/keypad_adc.c`
- **Current:** Cortex-M0+ lacks a hardware divider instruction, so every `/` or `%` calls `__aeabi_idiv` / the SIO divider (~20–40 cycles).
  - `SINE_32[...] * 5 / 7` (`SHOW_RAIN`, `SHOW_WAVE`)
  - `s_tick / 10`, `s_tick % 90`, `t % 12`, `i % 3`
  - `sum / ADC_AVG_SAMPLES` in `keypad_adc_read_raw()`
- **Proposed:**
  - Replace `SINE_32[...] * 5 / 7` with a small precomputed lookup table.
  - Use wrapping phase counters (`if (++p >= N) p = 0;`) instead of `% N` where convenient.
  - Ensure `ADC_AVG_SAMPLES` is a power of 2 (e.g. `8` or `16`) so averaging compiles to a single bit-shift.
- **Expected Win:** Faster 120 Hz show frames and cleaner CPU headroom.

---

## 4. 256-Byte `bit_reverse8()` Lookup Table
- **File:** `src/max7219.c` (`bit_reverse8`)
- **Current:** Performs 12 bitwise shift/mask/OR operations on every byte sent to `SPI0` when `MAX7219_MIRROR_X == 1`.
- **Proposed:** Replace with a `static const uint8_t REV8[256]` table (256 bytes in flash) for a single-instruction lookup.
- **Expected Win:** Minor CPU savings on every dirty row flush.

---

## 5. Dynamic `sysclk` Scaling & Longer Battery Sleep
- **Files:** `src/main.c`, `include/app_config.h`
- **Current:** RP2040 stays at full clock (`125/133 MHz`) even on battery backup, and Core 1 polls every `50 ms` (`APP_SLEEP_FRAME_US`) when `disp_sleep == true`.
- **Proposed:**
  - On `USB → Battery`, drop system clock (e.g. `set_sys_clock_khz(48000, true)`); restore full clock on `Battery → USB`. *(Verify SPI/I2C/ADC dividers re-lock cleanly before committing!)*
  - Increase `APP_SLEEP_FRAME_US` from `50000u` to `100000u` (10 Hz polling while screen is off).
- **Expected Win:** Significant battery life improvement during mains outages.

---

## 6. Split `shared_state_t` Snapshot from `cmd_q[]`
- **Files:** `include/shared_state.h`, `src/main.c`, `src/ui_engine.c`
- **Current:** `ui_engine_run()` copies the entire `shared_state_t` struct (including `cmd_q[8]`, which Core 1 only writes) under `spin_lock_blocking()` 120 times per second.
- **Proposed:** Group read-only Core 0 → Core 1 fields into a smaller `ui_snapshot_t` struct and only copy that inside the spinlock.
- **Expected Win:** Shorter spinlock critical sections and less `memcpy` overhead every 8.3 ms.

---

## 7. Place Hot SPI / IRQ Functions in SRAM (`__not_in_flash_func`)
- **Files:** `src/max7219.c`, `src/main.c`
- **Current:** `gp23_irq_cb()` and `max7219_flush()` execute from XIP QSPI flash.
- **Proposed:** Mark `gp23_irq_cb()` (and optionally `max7219_flush()`) with `__not_in_flash_func(...)`.
- **Expected Win:** Zero XIP flash cache-miss jitter on the DS3231 1 Hz `GP23` SQW edge interrupt and SPI transfers.
