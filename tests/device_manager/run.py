#!/usr/bin/env python3
"""Run the production device manager, controller and settings files on the host.

Only the hardware, radios, clock and display are replaced. Both kinds of board
are covered: with Bluetooth, and without it (ESP32-S2).
"""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SOURCES = [
    "DeviceManager", "DeviceManagerFiles", "NumberFormats", "EepromManager", "EepromStructs", "TemperatureFormats",
    "TempControl", "ChamberMode", "GlycolMode", "GlycolParams", "GlycolTuning", "GlycolCoolingController",
    "PredictiveCoastController", "AdaptiveDoseController", "TempSensor", "FilterFixed", "FilterCascaded", "Ticks",
    "ActuatorArduinoPin", "ActuatorTPLink", "BrewpiStrings", "OneWireTempSensor", "InkbirdTempSensor", "TiltTempSensor",
]
BOARDS = {
    "esp32": ["-DESP32_STOCK", "-DHAS_BLUETOOTH"],
    "esp32_s2": ["-DESP32S2"],
}


def main():
    json_headers = next((path for path in (ROOT / ".pio/libdeps").glob("*/ArduinoJson/src")
                         if (path / "ArduinoJson.h").is_file()), None)
    if json_headers is None:
        raise SystemExit("Build a firmware target first to install ArduinoJson.")
    with tempfile.TemporaryDirectory(prefix="brewpi-device-manager-") as temporary:
        build = Path(temporary)
        for header in list((ROOT / "src").glob("*.h")) + list((ROOT / "src/wireless").glob("*.h")):
            target = build / header.relative_to(ROOT / "src")
            target.parent.mkdir(exist_ok=True)
            shutil.copyfile(header, target)
        shutil.copytree(HERE / "shim", build, dirs_exist_ok=True)
        # Only the mount point differs from the device.
        mount = '#define FS_PREFIX "/littlefs"'
        access = (ROOT / "src/ESPEepromAccess.h").read_text()
        assert mount in access
        (build / "ESPEepromAccess.h").write_text(access.replace(mount, '#define FS_PREFIX "."'))
        for name in SOURCES:
            shutil.copyfile(ROOT / "src" / (name + ".cpp"), build / (name + ".cpp"))
        shutil.copyfile(HERE / "test.cpp", build / "test.cpp")
        for board, flags in BOARDS.items():
            print(f"Device manager on {board}", flush=True)
            files = build / ("files_" + board)
            files.mkdir()
            executable = build / ("test_" + board)
            subprocess.run([
                os.environ.get("CXX", "c++"), "-std=c++17", "-O1", "-g", "-fwrapv", "-fsanitize=address",
                "-w", "-DBREWPI_LCD", "-DBREWPI_IIC", "-DEXTERN_SENSOR_ACTUATOR_SUPPORT", "-DCONNECT_VIA_WIFI", *flags,
                "-include", str(build / "host.h"), "-I", str(build), "-isystem", str(json_headers),
                *[str(build / (name + ".cpp")) for name in SOURCES + ["test"]], "-o", str(executable),
            ], check=True)
            subprocess.run([str(executable)], cwd=files, check=True, env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
    print("Device manager regressions passed.")


if __name__ == "__main__":
    main()
