#!/usr/bin/env python3
"""Exercise the production I2C LCD driver against a simulated I2C bus."""

import os
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def main():
    with tempfile.TemporaryDirectory(prefix="brewpi-iic-lcd-") as temporary:
        binary = Path(temporary) / "test"
        subprocess.run([
            os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
            "-Wno-unused-parameter", "-funsigned-char",  # char is unsigned on Xtensa
            "-I", str(HERE / "shim"), "-I", str(ROOT / "src"),
            str(ROOT / "src/displays/IicLcd.cpp"), str(HERE / "test.cpp"), "-o", str(binary),
        ], check=True)
        subprocess.run([str(binary)], check=True)
    print("I2C LCD re-initialisation regressions passed.")


if __name__ == "__main__":
    main()
