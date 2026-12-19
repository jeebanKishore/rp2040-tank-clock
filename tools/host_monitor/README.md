# RP2040 Tank Clock — Host PC Telemetry Monitor

Sends **1 Hz** CPU, RAM (used/total), **aggregated all-drives** storage (used/total), and network download/upload speed to the clock over USB CDC serial (`115200` baud).

Open **`MENU → PC STATS`** on the clock to view:
- **Page 0 (default):** 4-in-1 live quadrant dashboard (`C`, `R`, `D`, `N` with digits & bars)
- **Pages 1–4** (`UP`/`DOWN`): `CPU %`, `RAM used/total GB`, `DSK used/total GB`, `DN / UP speed`

## 1. Install Dependencies
```bash
pip install psutil pyserial
```

## 2. Quick Test
```bash
python sysmon_sender.py
```
*(Or specify a port: `python sysmon_sender.py --port COM8`)*

## 3. Run Automatically at Login
- **Windows:**
  ```powershell
  powershell -ExecutionPolicy Bypass -File .\install_windows.ps1
  ```
- **Linux (`systemd --user`):**
  ```bash
  mkdir -p ~/.config/systemd/user
  cp tank-clock-sysmon.service ~/.config/systemd/user/
  systemctl --user daemon-reload
  systemctl --user enable --now tank-clock-sysmon.service
  ```
- **macOS (`launchd`):**
  1. Edit `/PATH/TO/5moduleRTCclock` in `com.tankclock.sysmon.plist`.
  2. Run:
     ```bash
     cp com.tankclock.sysmon.plist ~/Library/LaunchAgents/
     launchctl load ~/Library/LaunchAgents/com.tankclock.sysmon.plist
     ```
