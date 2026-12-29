#!/usr/bin/env python3
"""Test how temperatures and settings from clients are read.

The parser and the serial/upstream setting loader are compiled whole. The HTTP,
serial command and TempControl methods around them are extracted from the
current sources. Only platform I/O and the control algorithm are replaced.
"""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def definition(source, signature):
    start = source.index(signature)
    end = source.index("\n}", source.index("{", start)) + 2
    return source[start:end] + "\n"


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

    with tempfile.TemporaryDirectory(prefix="brewpi-setting-input-") as temporary:
        build = Path(temporary)
        shutil.copytree(HERE / "shim", build, dirs_exist_ok=True)
        for name in ["TemperatureFormats.cpp", "TemperatureFormats.h", "SettingLoader.cpp", "SettingLoader.h",
                     "EepromStructs.h", "GlycolCoolingAlgorithm.h", "JsonKeys.h"]:
            shutil.copyfile(ROOT / "src" / name, build / name)
        header = (ROOT / "src/TempControl.h").read_text()
        (build / "Modes.h").write_text(
            header[header.index("namespace Modes"):header.index("\n};", header.index("namespace Modes")) + 3])

        constants = (ROOT / "src/EepromStructs.cpp").read_text()
        control = (ROOT / "src/TempControl.cpp").read_text()
        http = (ROOT / "src/http_server.cpp").read_text()
        commands = (ROOT / "src/CommandProcessor.cpp").read_text()
        source = '#include "TempControl.h"\n#include "PiLink.h"\n#include "http_server.h"\n#include <cmath>\n'
        for origin, signatures in [
            (constants, ["ControlConstants::ControlConstants()", "void ControlConstants::setDefaults()",
                         "ControlSettings::ControlSettings()", "void ControlSettings::setDefaults()"]),
            (control, ["void TempControl::setMode(", "void TempControl::setBeerTemp(",
                       "void TempControl::setFridgeTemp("]),
            (http, ["bool processUpdateModeJson(", "bool processControlConstantsJson("]),
            (commands, ["void CommandProcessor::processSettingsJson()", "void CommandProcessor::setDeviceNames()"]),
        ]:
            for signature in signatures:
                source += definition(origin, signature)
        (build / "extracted.cpp").write_text(source)

        for test, sources in [("parser_test", []), ("settings_test", ["SettingLoader.cpp", "extracted.cpp"])]:
            executable = build / test
            subprocess.run(
                [os.environ.get("CXX", "c++"), "-std=c++17", "-O1", "-g", "-Wall", "-Wextra",
                 "-Wno-unused-parameter", "-Wno-shift-negative-value",
                 # The default constants shift negative numbers, which every compiler used here defines.
                 "-fsanitize=address,undefined", "-fno-sanitize=shift-base", "-fno-sanitize-recover=all",
                 "-I", str(build), "-I", str(json_headers), str(build / "TemperatureFormats.cpp"),
                 *(str(build / name) for name in sources), str(HERE / f"{test}.cpp"), "-o", str(executable)],
                check=True,
            )
            subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    main()
