# Build 1:1 WASM firmware simulator into docs/tank_clock_sim.js
$ErrorActionPreference = 'Stop'
$cmd = 'call C:\emsdk\emsdk_env.bat >nul && emcc -O2 -std=gnu11 -Iwasm/shim -Iinclude -Isrc ' +
       'wasm/sim_bridge.c wasm/shim/max7219.c wasm/shim/hw_selftest.c ' +
       'src/ui_engine.c src/ambient_shows.c src/mini_games.c src/fx_engine.c ' +
       'src/anim_engine.c src/odo_engine.c src/pet_engine.c src/moon_phase.c ' +
       'src/font_5x7.c src/font_bold7x8.c src/keypad_adc.c ' +
       '-sSINGLE_FILE=1 -sMODULARIZE=1 -sEXPORT_NAME=createTankClockSim ' +
       '-sEXPORTED_FUNCTIONS=[_sim_init,_sim_tick,_sim_set_time,_sim_set_env,_sim_set_btn,_sim_get_fb_ptr,_sim_get_intens_ptr,_sim_get_sleep,_sim_pop_audio_cue,_sim_get_reboot_flag,_sim_trigger_alarm,_sim_set_pc_stats] ' +
       '-sEXPORTED_RUNTIME_METHODS=[HEAPU8] -o docs/tank_clock_sim.js'
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Host "Built docs/tank_clock_sim.js successfully."
