#!/usr/bin/env python3
"""Test production settings file I/O against a temporary host filesystem."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--arduinojson", type=Path)
    args = parser.parse_args()
    candidates = ([args.arduinojson] if args.arduinojson else
                  (ROOT / ".pio/libdeps").glob("*/ArduinoJson/src"))
    json_headers = next((path for path in candidates
                         if (path / "ArduinoJson.h").is_file()), None)
    if json_headers is None:
        parser.error("Build firmware first, or supply --arduinojson PATH")

    with tempfile.TemporaryDirectory(prefix="brewpi-settings-persistence-") as temporary:
        build = Path(temporary)
        shutil.copytree(HERE / "shim", build, dirs_exist_ok=True)
        for name in ["EepromStructs.cpp", "EepromStructs.h", "TemperatureFormats.h",
                     "GlycolCoolingAlgorithm.h", "JsonKeys.h", "getGuid.h"]:
            shutil.copyfile(ROOT / "src" / name, build / name)
        # Only the mount point differs from the device.
        mount = '#define FS_PREFIX "/littlefs"'
        access = (ROOT / "src/ESPEepromAccess.h").read_text()
        assert mount in access
        (build / "ESPEepromAccess.h").write_text(access.replace(mount, '#define FS_PREFIX "."'))
        control = (ROOT / "src/TempControl.h").read_text()
        end = control.index("\n};", control.index("namespace Modes")) + 3
        (build / "MinTimesTypes.h").write_text(
            control[control.index("enum MinTimesSettingsChoice"):end])
        shutil.copyfile(HERE / "test.cpp", build / "test.cpp")
        executable = build / "settings-persistence-test"
        subprocess.run(
            [os.environ.get("CXX", "c++"), "-std=c++17", "-O2", "-Wall", "-Wextra",
             "-Wno-unused-parameter", "-Wno-shift-negative-value", "-pthread", "-I", str(build), "-I", str(json_headers),
             str(build / "EepromStructs.cpp"), str(build / "test.cpp"),
             "-o", str(executable)], check=True,
        )
        subprocess.run([str(executable)], cwd=build, check=True)


if __name__ == "__main__":
    main()
