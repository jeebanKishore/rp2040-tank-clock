#!/usr/bin/env python3
"""
RP2040 Desktop Tank Clock - USB System Monitor

Supports:
    Windows 10 / Windows 11
    Linux
    macOS

GPU monitoring:
    Intel HD / UHD / Iris / Iris Xe (Windows)
    AMD Radeon (Windows)
    NVIDIA (nvidia-smi)

Dependencies:
    pip install psutil pyserial

USB packet format:
    SYS cpu ram_pct ram_used_mb ram_total_mb
        disk_pct disk_used_gb disk_total_gb
        download_kbps upload_kbps gpu_pct

Update interval:
    1 second by default
"""

import argparse
import os
import platform
import re
import shutil
import subprocess
import sys
import threading
import time

try:
    import psutil
    import serial
    import serial.tools.list_ports
except ImportError as exc:
    sys.stderr.write(
        f"Missing dependency: {exc}\n"
        "Install using: pip install psutil pyserial\n"
    )
    sys.exit(1)


# ============================================================
# CONFIGURATION
# ============================================================

RP2040_VID = 0x2E8A

DEFAULT_BAUD = 115200
DEFAULT_INTERVAL = 1.0

IS_WINDOWS = sys.platform == "win32"

NVIDIA_SMI = shutil.which("nvidia-smi")

CREATE_NO_WINDOW = (
    subprocess.CREATE_NO_WINDOW
    if IS_WINDOWS
    else 0
)


# ============================================================
# RP2040 USB DETECTION
# ============================================================

def find_pico_port(explicit_port=None):

    if explicit_port:
        return explicit_port

    try:
        ports = serial.tools.list_ports.comports()

        for port in ports:

            if port.vid == RP2040_VID:
                return port.device

            description = (
                port.description or ""
            ).lower()

            if (
                "rp2040" in description
                or "pico" in description
            ):
                return port.device

    except Exception:
        pass

    return None


# ============================================================
# DISK USAGE
# ============================================================

def get_aggregated_disk_usage():

    seen_devices = set()

    total = 0
    used = 0

    skip_fs = {
        "squashfs",
        "tmpfs",
        "devtmpfs",
        "proc",
        "sysfs",
        "cgroup",
        "cgroup2",
        "overlay",
    }

    try:
        partitions = psutil.disk_partitions(
            all=False
        )

        for partition in partitions:

            filesystem = (
                partition.fstype or ""
            ).lower()

            if filesystem in skip_fs:
                continue

            if "cdrom" in (
                partition.opts or ""
            ).lower():
                continue

            device = (
                partition.device
                or partition.mountpoint
            )

            if device in seen_devices:
                continue

            try:
                usage = psutil.disk_usage(
                    partition.mountpoint
                )

            except OSError:
                continue

            if usage.total <= 0:
                continue

            seen_devices.add(device)

            total += usage.total
            used += usage.used

    except Exception:
        pass

    if total <= 0:
        return 0, 0, 0

    percent = round(
        used * 100.0 / total
    )

    used_gb = used // (1024 ** 3)
    total_gb = total // (1024 ** 3)

    return (
        int(percent),
        int(used_gb),
        int(total_gb)
    )


# ============================================================
# GPU MONITOR
# ============================================================

class GPUMonitor:

    """
    GPU monitoring:

    Windows:
        Uses a persistent PowerShell process to read
        Windows GPU Engine performance counters.

    NVIDIA on other platforms:
        Uses nvidia-smi.

    The GPU value is updated independently from
    the USB transmission loop.
    """

    def __init__(self):

        self.gpu_percent = 0

        self.lock = threading.Lock()

        self.running = False

        self.thread = None

        self.process = None

        self.last_sample = 0.0


    def start(self):

        if self.running:
            return

        self.running = True

        self.thread = threading.Thread(
            target=self._monitor_loop,
            daemon=True
        )

        self.thread.start()


    def stop(self):

        self.running = False

        process = self.process

        if process is not None:
            try:
                process.terminate()
            except Exception:
                pass

        if self.thread is not None:
            self.thread.join(timeout=2)


    def get_percent(self):

        with self.lock:

            if (
                self.last_sample
                and time.monotonic() - self.last_sample < 5
            ):
                return self.gpu_percent

            return 0


    def _set_percent(self, value):

        try:
            value = int(round(float(value)))

            value = max(
                0,
                min(100, value)
            )

            with self.lock:
                self.gpu_percent = value
                self.last_sample = time.monotonic()

        except Exception:
            pass


    # --------------------------------------------------------
    # NVIDIA GPU
    # --------------------------------------------------------

    def _read_nvidia(self):

        if not NVIDIA_SMI:
            return None

        try:

            output = subprocess.check_output(
                [
                    NVIDIA_SMI,
                    "--query-gpu=utilization.gpu",
                    "--format=csv,noheader,nounits"
                ],
                stderr=subprocess.DEVNULL,
                timeout=2,
                creationflags=CREATE_NO_WINDOW
            )

            lines = output.decode(
                "ascii",
                errors="ignore"
            ).strip().splitlines()

            values = []

            for line in lines:

                try:
                    values.append(
                        int(line.strip())
                    )
                except ValueError:
                    continue

            if values:
                return max(values)

        except Exception:
            pass

        return None


    # --------------------------------------------------------
    # WINDOWS GPU PERFORMANCE COUNTERS
    # --------------------------------------------------------

    def _monitor_windows(self):

        """
        Persistent PowerShell process.

        Collects GPU Engine utilization every second.

        Groups process-level readings by GPU engine
        and uses the busiest engine group.

        Avoids creating a new PowerShell process
        for every telemetry packet.
        """

        powershell = (
            shutil.which("powershell.exe")
            or "powershell.exe"
        )

        ps_script = r"""
$ErrorActionPreference = 'Stop'

while ($true) {

    try {

        $samples = (
            Get-Counter `
                '\GPU Engine(*)\Utilization Percentage' `
                -ErrorAction Stop
        ).CounterSamples

        $groups = $samples |
            Where-Object {
                $_.InstanceName -match 'engtype_'
            } |
            Group-Object {

                $name = $_.InstanceName

                if (
                    $name -match
                    '(luid_.*?_phys_\d+_eng_\d+_engtype_[^_]+)'
                ) {
                    $matches[1]
                }
                elseif (
                    $name -match
                    '(eng_\d+_engtype_[^_]+)'
                ) {
                    $matches[1]
                }
                else {
                    $name
                }
            }

        $maximum = 0.0

        foreach ($group in $groups) {

            $sum = 0.0

            foreach ($sample in $group.Group) {

                $value = $sample.CookedValue

                if ($null -ne $value) {
                    $sum += [double]$value
                }
            }

            if ($sum -gt $maximum) {
                $maximum = $sum
            }
        }

        $maximum = [math]::Max(
            0,
            [math]::Min(100, $maximum)
        )

        $result = [math]::Round($maximum)

        [Console]::Out.WriteLine(
            [int]$result
        )

        [Console]::Out.Flush()

    }
    catch {

        [Console]::Out.WriteLine("0")
        [Console]::Out.Flush()

        Start-Sleep -Seconds 2
    }
}
"""

        while self.running:

            try:

                self.process = subprocess.Popen(
                    [
                        powershell,
                        "-NoProfile",
                        "-NonInteractive",
                        "-Command",
                        ps_script
                    ],
                    stdout=subprocess.PIPE,
                    stderr=subprocess.DEVNULL,
                    stdin=subprocess.DEVNULL,
                    text=True,
                    bufsize=1,
                    creationflags=CREATE_NO_WINDOW
                )

                while self.running:

                    line = self.process.stdout.readline()

                    if not line:
                        break

                    line = line.strip()

                    try:
                        value = float(line)
                        self._set_percent(value)

                    except ValueError:
                        continue

            except Exception:
                pass

            finally:

                if self.process is not None:

                    try:
                        self.process.terminate()

                        self.process.wait(
                            timeout=2
                        )

                    except Exception:
                        try:
                            self.process.kill()
                        except Exception:
                            pass

                    self.process = None

            if self.running:
                time.sleep(3)


    # --------------------------------------------------------
    # NVIDIA MONITOR
    # --------------------------------------------------------

    def _monitor_nvidia(self):

        while self.running:

            value = self._read_nvidia()

            if value is not None:
                self._set_percent(value)

            time.sleep(1)


    # --------------------------------------------------------
    # WINDOWS DIRECT PDH GPU READER (zero subprocess overhead)
    # --------------------------------------------------------

    def _monitor_windows_pdh(self):

        import ctypes

        PDH_FMT_DOUBLE = 0x00000200
        PDH_MORE_DATA = 0x800007D2

        class _FmtValue(ctypes.Structure):
            _fields_ = [
                ("CStatus", ctypes.c_ulong),
                ("doubleValue", ctypes.c_double),
            ]

        class _FmtItem(ctypes.Structure):
            _fields_ = [
                ("szName", ctypes.c_wchar_p),
                ("FmtValue", _FmtValue),
            ]

        try:
            pdh = ctypes.WinDLL("pdh.dll")
            query = ctypes.c_void_p()
            counter = ctypes.c_void_p()

            if pdh.PdhOpenQueryW(None, 0, ctypes.byref(query)) != 0:
                return False

            path = r"\GPU Engine(*engtype_3D)\Utilization Percentage"
            if pdh.PdhAddEnglishCounterW(query, path, 0, ctypes.byref(counter)) != 0:
                pdh.PdhCloseQuery(query)
                return False

            # Baseline sample
            pdh.PdhCollectQueryData(query)
            time.sleep(0.5)

            while self.running:
                if pdh.PdhCollectQueryData(query) == 0:
                    buf_size = ctypes.c_ulong(0)
                    item_count = ctypes.c_ulong(0)
                    rc = pdh.PdhGetFormattedCounterArrayW(
                        counter,
                        PDH_FMT_DOUBLE,
                        ctypes.byref(buf_size),
                        ctypes.byref(item_count),
                        None,
                    )
                    if rc == PDH_MORE_DATA and buf_size.value > 0:
                        buf = ctypes.create_string_buffer(buf_size.value)
                        rc = pdh.PdhGetFormattedCounterArrayW(
                            counter,
                            PDH_FMT_DOUBLE,
                            ctypes.byref(buf_size),
                            ctypes.byref(item_count),
                            buf,
                        )
                        if rc == 0:
                            items = ctypes.cast(buf, ctypes.POINTER(_FmtItem))
                            total = 0.0
                            for i in range(item_count.value):
                                v = items[i].FmtValue.doubleValue
                                if v > 0.0:
                                    total += v
                            self._set_percent(total)
                    elif rc == 0:
                        self._set_percent(0)
                time.sleep(1.0)

            pdh.PdhCloseQuery(query)
            return True

        except Exception:
            return False


    # --------------------------------------------------------
    # MAIN GPU MONITOR THREAD
    # --------------------------------------------------------

    def _monitor_loop(self):

        if IS_WINDOWS:

            # Prefer zero-subprocess direct PDH; fall back to PowerShell if unavailable.
            if not self._monitor_windows_pdh():
                self._monitor_windows()

        elif NVIDIA_SMI:

            self._monitor_nvidia()

        else:

            # Unsupported GPU monitoring platform.
            while self.running:
                time.sleep(5)


# ============================================================
# MAIN TELEMETRY SENDER
# ============================================================

def main():

    parser = argparse.ArgumentParser(
        description=(
            "RP2040 Desktop Tank Clock USB "
            "System Telemetry Sender"
        )
    )

    parser.add_argument(
        "--port",
        default=None,
        help="Serial port: COM8, /dev/ttyACM0, etc."
    )

    parser.add_argument(
        "--baud",
        type=int,
        default=DEFAULT_BAUD
    )

    parser.add_argument(
        "--interval",
        type=float,
        default=DEFAULT_INTERVAL
    )

    args = parser.parse_args()

    if args.interval <= 0:
        parser.error(
            "--interval must be greater than zero"
        )

    # --------------------------------------------------------
    # INITIALIZE CPU/NETWORK COUNTERS
    # --------------------------------------------------------

    psutil.cpu_percent(interval=None)

    previous_network = (
        psutil.net_io_counters()
    )

    previous_time = time.monotonic()

    # --------------------------------------------------------
    # START GPU MONITOR
    # --------------------------------------------------------

    gpu_monitor = GPUMonitor()

    gpu_monitor.start()

    # --------------------------------------------------------
    # SERIAL CONNECTION
    # --------------------------------------------------------

    ser = None

    try:

        while True:

            loop_start = time.monotonic()

            # ----------------------------------------------
            # CONNECT TO RP2040
            # ----------------------------------------------

            if ser is None:

                port = find_pico_port(
                    args.port
                )

                if not port:

                    time.sleep(2)
                    continue

                try:

                    ser = serial.Serial(
                        port,
                        args.baud,
                        timeout=0.5,
                        write_timeout=0.5
                    )

                    ser.dtr = True

                    # Reset network baseline to avoid
                    # averaging across disconnection time.
                    previous_network = (
                        psutil.net_io_counters()
                    )

                    previous_time = (
                        time.monotonic()
                    )

                except Exception:

                    if ser is not None:
                        try:
                            ser.close()
                        except Exception:
                            pass

                    ser = None

                    time.sleep(2)
                    continue

            # ----------------------------------------------
            # TIME DELTA
            # ----------------------------------------------

            current_time = time.monotonic()

            dt = max(
                current_time - previous_time,
                0.2
            )

            previous_time = current_time

            # ----------------------------------------------
            # CPU USAGE
            # ----------------------------------------------

            cpu = int(
                round(
                    psutil.cpu_percent(
                        interval=None
                    )
                )
            )

            # ----------------------------------------------
            # RAM USAGE
            # ----------------------------------------------

            memory = (
                psutil.virtual_memory()
            )

            ram_percent = int(
                round(memory.percent)
            )

            ram_used_mb = int(
                memory.used // (1024 ** 2)
            )

            ram_total_mb = int(
                memory.total // (1024 ** 2)
            )

            # ----------------------------------------------
            # DISK USAGE
            # ----------------------------------------------

            (
                disk_percent,
                disk_used_gb,
                disk_total_gb

            ) = get_aggregated_disk_usage()

            # ----------------------------------------------
            # NETWORK USAGE
            # ----------------------------------------------

            network = psutil.net_io_counters()

            if network and previous_network:

                received = max(
                    0,
                    network.bytes_recv
                    - previous_network.bytes_recv
                )

                sent = max(
                    0,
                    network.bytes_sent
                    - previous_network.bytes_sent
                )

                download_kbps = int(
                    received / 1024.0 / dt
                )

                upload_kbps = int(
                    sent / 1024.0 / dt
                )

            else:

                download_kbps = 0
                upload_kbps = 0

            previous_network = network

            # ----------------------------------------------
            # GPU USAGE
            # ----------------------------------------------

            gpu_percent = (
                gpu_monitor.get_percent()
            )

            # ----------------------------------------------
            # BUILD SYS PACKET
            # ----------------------------------------------

            packet = (

                f"SYS "
                f"{cpu} "
                f"{ram_percent} "
                f"{ram_used_mb} "
                f"{ram_total_mb} "
                f"{disk_percent} "
                f"{disk_used_gb} "
                f"{disk_total_gb} "
                f"{download_kbps} "
                f"{upload_kbps} "
                f"{gpu_percent}\n"

            )

            # ----------------------------------------------
            # SEND OVER USB SERIAL
            # ----------------------------------------------

            try:

                ser.write(
                    packet.encode("ascii")
                )

                ser.flush()

                # Drain incoming responses
                if ser.in_waiting:

                    ser.read(
                        ser.in_waiting
                    )

            except (
                serial.SerialException,
                OSError,
                Exception
            ):

                try:
                    ser.close()
                except Exception:
                    pass

                ser = None

                time.sleep(2)
                continue

            # ----------------------------------------------
            # MAINTAIN UPDATE INTERVAL
            # ----------------------------------------------

            elapsed = (
                time.monotonic()
                - loop_start
            )

            delay = max(
                0,
                args.interval - elapsed
            )

            time.sleep(delay)

    except KeyboardInterrupt:
        pass

    finally:

        gpu_monitor.stop()

        if ser is not None:

            try:
                ser.close()
            except Exception:
                pass


# ============================================================
# ENTRY POINT
# ============================================================

if __name__ == "__main__":
    main()