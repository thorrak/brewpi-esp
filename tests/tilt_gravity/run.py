#!/usr/bin/env python3
"""Check how long the production Tilt code keeps reporting its last gravity."""

import os
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def main():
    with tempfile.TemporaryDirectory(prefix="brewpi-tilt-gravity-") as temporary:
        binary = Path(temporary) / "test"
        subprocess.run([
            os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
            "-Wno-sign-compare", "-Wno-unused-parameter", "-DHAS_BLUETOOTH",
            "-I", str(HERE / "shim"), "-I", str(ROOT / "tests/bluetooth_watchdog/shim"), "-I", str(ROOT / "src"),
            str(ROOT / "src/wireless/Tilt.cpp"), str(HERE / "test.cpp"), "-o", str(binary),
        ], check=True)
        subprocess.run([str(binary)], check=True)
    print("Tilt gravity timeout regressions passed.")


if __name__ == "__main__":
    main()
