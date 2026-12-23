#!/usr/bin/env python3
"""Run the production TP-Link scanner across 49.7 days of uptime.

Only the clock, WiFi state, device table and UDP socket are replaced.
"""
import os
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def main():
    json_headers = next((path for path in (ROOT / ".pio/libdeps").glob("*/ArduinoJson/src")
                         if (path / "ArduinoJson.h").is_file()), None)
    if json_headers is None:
        raise SystemExit("Build a firmware target first to install ArduinoJson.")
    with tempfile.TemporaryDirectory(prefix="brewpi-tplink-scanner-") as temporary:
        binary = Path(temporary) / "test"
        subprocess.run([
            os.environ.get("CXX", "c++"), "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
            "-DEXTERN_SENSOR_ACTUATOR_SUPPORT",
            "-I", str(HERE / "shim"), "-I", str(ROOT / "src/tplink"), "-I", str(json_headers),
            str(ROOT / "src/tplink/TPLinkPlug.cpp"), str(ROOT / "src/tplink/TPLinkDevice.cpp"),
            str(HERE / "test.cpp"), "-o", str(binary),
        ], check=True)
        subprocess.run([str(binary)], check=True)
    print("TP-Link scanner uptime regressions passed.")


if __name__ == "__main__":
    main()
