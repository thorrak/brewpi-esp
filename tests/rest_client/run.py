#!/usr/bin/env python3
"""Run the production Fermentrack client against a fake server and clock.

The HTTP library, clock, WiFi, device table and display are replaced. Parsing,
settings storage and minimum times are the production code.
"""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def body(source, signature):
    start = source.index(signature)
    return source[start:source.index("\n}", source.index("{", start)) + 2] + "\n"


def main():
    json_headers = next((path for path in (ROOT / ".pio/libdeps").glob("*/ArduinoJson/src")
                         if (path / "ArduinoJson.h").is_file()), None)
    if json_headers is None:
        raise SystemExit("Build a firmware target first to install ArduinoJson.")
    with tempfile.TemporaryDirectory(prefix="brewpi-rest-client-") as temporary:
        build = Path(temporary)
        shutil.copytree(HERE / "shim", build, dirs_exist_ok=True)
        for name in ["EepromStructs.cpp", "EepromStructs.h", "TemperatureFormats.cpp", "TemperatureFormats.h",
                     "SettingLoader.cpp", "SettingLoader.h", "GlycolCoolingAlgorithm.h", "JsonKeys.h",
                     "JsonMessages.h", "getGuid.h"]:
            shutil.copyfile(ROOT / "src" / name, build / name)
        # Only the mount point differs from the device.
        mount = '#define FS_PREFIX "/littlefs"'
        access = (ROOT / "src/ESPEepromAccess.h").read_text()
        assert mount in access
        access = access[:access.index("class ESPEepromAccess")]
        (build / "ESPEepromAccess.h").write_text(access.replace(mount, '#define FS_PREFIX "."'))
        control = (ROOT / "src/TempControl.h").read_text()
        end = control.index("\n};", control.index("namespace Modes")) + 3
        (build / "MinTimesTypes.h").write_text(
            "#pragma once\n" + control[control.index("enum MinTimesSettingsChoice"):end])
        source = (ROOT / "src/TempControl.cpp").read_text()
        (build / "ControlBodies.cpp").write_text(
            '#include "TempControl.h"\n#include "EepromManager.h"\n' + "".join(body(source, signature) for signature in [
                "void TempControl::storeSettings()", "void TempControl::loadDefaultSettings()",
                "void TempControl::resetSettingsToDefaults()", "void TempControl::storeConstants()",
                "void TempControl::loadDefaultConstants()", "void TempControl::resetConstantsToDefaults()",
                "void TempControl::initFilters()",
                "MinTimes::MinTimes()", "void MinTimes::setDefaults()", "void MinTimes::resetForControllerType(bool glycol)",
                "void MinTimes::storeToFilesystem()",
                "void MinTimes::loadFromFilesystem()", "void MinTimes::toJson(JsonDocument &doc)"]))
        for name in ["test.cpp", "rest_client_host.h"]:
            shutil.copyfile(HERE / name, build / name)
        binary, lcd_binary = build / "rest-client-test", build / "rest-client-test-lcd"
        compile_command = [
            os.environ.get("CXX", "c++"), "-std=c++17", "-O1", "-g", "-fwrapv", "-Wall", "-Wextra",
            "-Wno-unused-parameter", "-Wno-shift-negative-value", "-Wno-vla-cxx-extension", "-fsanitize=address,undefined",
            "-fno-sanitize-recover=undefined", "-fno-sanitize=shift", "-I", str(build), "-I", str(ROOT / "src/rest"), "-I", str(json_headers),
            *[str(build / name) for name in ["EepromStructs.cpp", "TemperatureFormats.cpp", "SettingLoader.cpp",
                                             "ControlBodies.cpp", "test.cpp"]],
            str(ROOT / "src/rest/rest_send.cpp"), str(ROOT / "src/rest/rest_processing.cpp"),
        ]
        # The type of display only changes what is reported about it.
        compilers = [subprocess.Popen([*compile_command, "-DBREWPI_TFT", "-o", str(binary)]),
                     subprocess.Popen([*compile_command, "-DBREWPI_IIC", "-o", str(lcd_binary)])]
        if any([compiler.wait() for compiler in compilers]):
            raise SystemExit("The tests don't compile.")
        subprocess.run([str(binary), *sys.argv[1:]], cwd=build, check=True)
        subprocess.run([str(lcd_binary), "test_display_type_is_reported"], cwd=build, check=True)
    print("Fermentrack client regressions passed.")


if __name__ == "__main__":
    main()
