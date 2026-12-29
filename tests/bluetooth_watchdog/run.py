#!/usr/bin/env python3
"""Exercise the production BLE scanner watchdog with a simulated radio and clock."""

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
    with tempfile.TemporaryDirectory(prefix="brewpi-bluetooth-watchdog-") as temporary:
        binary = Path(temporary) / "test"
        subprocess.run([
            os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
            "-Wno-sign-compare", "-Wno-unused-parameter", "-Wno-deprecated-declarations", "-DHAS_BLUETOOTH",
            "-I", str(HERE / "shim"), "-I", str(ROOT / "src"), "-I", str(json_headers),
            str(ROOT / "src/wireless/BTScanner.cpp"), str(HERE / "test.cpp"), "-o", str(binary),
        ], check=True)
        # One process per scenario: the scanner keeps its state for the boot.
        for scenario in ("nothing_heard", "heard_then_silent", "still_heard", "paused"):
            subprocess.run([str(binary), scenario], check=True)
    print("Bluetooth scanner watchdog regressions passed.")


if __name__ == "__main__":
    main()
