#!/usr/bin/env python3
"""Check how device definitions get from the HTTP task to the control loop.

The handler, the queue and the DeviceDefinition struct are the production ones.
Only the parts that need hardware are replaced.
"""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def definition(source, signature, end="\n}"):
    start = source.index(signature)
    return source[start:source.index(end, source.index("{", start)) + len(end)] + "\n"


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

    with tempfile.TemporaryDirectory(prefix="brewpi-device-updates-") as temporary:
        build = Path(temporary)
        shutil.copytree(HERE / "shim", build, dirs_exist_ok=True)
        for name in ["http_server.h", "JsonKeys.h"]:
            shutil.copyfile(ROOT / "src" / name, build / name)
        hardware = (ROOT / "src/EepromStructs.h").read_text()
        devices = (ROOT / "src/DeviceManager.h").read_text()
        (build / "DeviceDefinition.h").write_text(
            definition(hardware, "enum DeviceHardware", "\n};") + definition(devices, "struct DeviceDefinition", "\n};"))
        http = (ROOT / "src/http_server.cpp").read_text()
        source = '#include "Platform.h"\n'
        for signature in ["bool processDeviceUpdateJson(", "bool httpServer::queueDeviceDefinition(",
                          "void httpServer::processQueuedDeviceDefinition()"]:
            source += definition(http, signature)
        (build / "extracted.cpp").write_text(source)

        for sanitizer in ["address,undefined", "thread"]:
            executable = build / "device_updates_test"
            subprocess.run(
                [os.environ.get("CXX", "c++"), "-std=c++17", "-O1", "-g", "-Wall", "-Wextra",
                 "-Wno-unused-parameter", "-pthread", f"-fsanitize={sanitizer}", "-fno-sanitize-recover=all",
                 "-DENABLE_HTTP_INTERFACE", "-DEXTERN_SENSOR_ACTUATOR_SUPPORT",
                 "-I", str(build), "-I", str(json_headers), str(build / "extracted.cpp"),
                 str(HERE / "test.cpp"), "-o", str(executable)],
                check=True,
            )
            subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    main()
