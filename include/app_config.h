#ifndef APP_CONFIG_H
#define APP_CONFIG_H

// ============================================================================
// Central Behavioral & Timing Constants (Single Source of Truth)
// ============================================================================

// --- System & Safety ---
#define APP_WATCHDOG_TIMEOUT_MS     4000u
#define APP_IP5306_KEEPALIVE_MS     20000u
#define APP_EMI_REFRESH_MS          10000u

// --- Power / Battery Mode ---
#define APP_BAT_FIXED_BRIGHTNESS    0x00u   // Locked 1/32 duty on battery (0x00..0x0F)
#define APP_BAT_SLEEP_DELAY_MS      2000u   // Auto display-off after USB removal (matches unplug anim)
#define APP_BAT_KEY_WAKE_MS         5000u   // Display peek duration on key press in battery mode
#define APP_USB_PLUG_ANIM_MS        4000u   // Retro USB plugged-in animation duration
#define APP_USB_UNPLUG_ANIM_MS      2000u   // Retro USB detached animation before display-off

// --- Auto Brightness (4-Zone Circadian USB Mode) ---
#define APP_NIGHT_START_HOUR        23u     // 23:00 -> night
#define APP_NIGHT_END_HOUR          6u      // 06:30 -> dawn
#define APP_NIGHT_END_MIN           30u
#define APP_AUTO_BRT_NIGHT          0x00u   // 23:00..06:29 (1/32 duty)
#define APP_AUTO_BRT_DAWN           0x01u   // 06:30..08:59
#define APP_AUTO_BRT_DAY            0x02u   // 09:00..19:29 (indoor friendly)
#define APP_AUTO_BRT_EVENING        0x01u   // 19:30..22:59

// --- Alarms & Chimes ---
#define APP_ALARM_AUTO_STOP_MIN     3u
#define APP_ALARM_AUTO_STOP_MS      (APP_ALARM_AUTO_STOP_MIN * 60000u)
#define APP_ALARM_SNOOZE_MIN        5u
#define APP_ALARM_STOP_HOLD_MS      3000u   // Hold POWER for 3 s to stop ringing alarm
#define APP_ALARM_STAGE1_END_MS     20000u  // Gentle blip
#define APP_ALARM_STAGE2_END_MS     45000u  // Moderate double-beep
#define APP_ALARM_STAGE3_END_MS     90000u  // Firm triple-beep -> urgent continuous
#define APP_CHIME_START_HOUR        7u      // Daytime hourly chime window
#define APP_CHIME_END_HOUR          22u
#define APP_KEY_CHIRP_MS            15u
#define APP_CHIME_CHIRP_MS          40u

// --- UI & Animations ---
#define APP_MENU_AUTO_HOME_MS       20000u
#define APP_SAVED_HUD_MS            1500u
#define APP_ALARM_OFF_HUD_MS        2200u
#define APP_SNOOZE_ANIM_MS          2600u
#define APP_BRT_HUD_MS              1200u   // Keep B:xx HUD visible until save triggers
#define APP_BRT_SAVE_DELAY_MS       1200u   // Save cleanly right as HUD closes
#define APP_UI_FRAME_US             8333u   // 120.0 Hz fixed-timestep UI loop
#define APP_SLEEP_FRAME_US          100000u // 10.0 Hz polling when display is off (battery savings)
#define APP_KEY_DEBOUNCE_SAMPLES    6u      // 6 x 8.33 ms = 50 ms RC-glitch immunity
#define APP_SCROLL_LEAD_MS          600u
#define APP_SCROLL_PX_MS            33u     // Exact 4 frames at 120 Hz (silky scroll)
#define APP_SCROLL_TAIL_MS          600u
#define APP_KEY_REPEAT_DELAY_MS     450u
#define APP_KEY_REPEAT_RATE_MS      110u
#define APP_AUTO_REPEAT_RATE_MS     150u
#define APP_SHOW_CAP_MIN            0x03u
#define APP_SHOW_CAP_SPAN           0x02u
#define APP_FX_IN_MENUS             0
#define APP_AMPM_ICON               1

// --- Odometer Roll Engine ---
#define ODO_DUR_MS          300   /* clock digit roll */
#define ODO_STAGGER_MS       70   /* carry ripple per digit */
#define ODO_MENU_DUR_MS     220
#define ODO_EDIT_DUR_MS     160
#define ODO_REPEAT_DUR_MS    90   /* used while key auto-repeat is active */
#define ODO_GAP_ROWS          1
#define ODO_OVS_ENABLE        0

#endif // APP_CONFIG_H
