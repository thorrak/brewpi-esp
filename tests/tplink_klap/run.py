#!/usr/bin/env python3
"""Exercise the firmware's support for authenticated Kasa devices against simulated ones.

KLAP is the authenticated, encrypted protocol that newer Kasa firmware requires.
The simulated device here follows python-kasa's klaptransport.py (the reference
the firmware's implementation was ported from), using Python's hashlib and the
`openssl` command line tool for AES - so that nothing is shared with the code
under test.

Two things are checked:
 - the KLAP transport itself (handshake, credentials fallbacks, encryption), and
 - the worker which uses it to find, read and switch plugs, against simulated
   plugs/strips speaking each of the two command sets ("IOT" and "SMART"). Their
   responses are modelled on python-kasa's device fixtures.

Needs a firmware target to have been built (for ArduinoJson, and ESP-IDF's copy
of the mbedTLS sources) and `openssl`.
"""

import base64

import hashlib
import http.server
import json
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import tempfile
import threading

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]

MBEDTLS_SOURCES = ["md.c", "md5.c", "sha1.c", "sha256.c", "aes.c", "platform_util.c", "base64.c", "constant_time.c"]


def md5(data):
    return hashlib.md5(data).digest()


def sha1(data):
    return hashlib.sha1(data).digest()


def sha256(data):
    return hashlib.sha256(data).digest()


def aes_cbc(key, iv, data, decrypt=False):
    """AES-128-CBC with PKCS7 padding."""
    command = ["openssl", "enc", "-aes-128-cbc", "-K", key.hex(), "-iv", iv.hex()]
    if decrypt:
        command.append("-d")
    return subprocess.run(command, input=data, stdout=subprocess.PIPE, check=True).stdout


def auth_hash(login_version, username, password):
    if login_version == 2:
        return sha256(sha1(username.encode()) + sha1(password.encode()))
    return md5(md5(username.encode()) + md5(password.encode()))


class Device:
    """The device's side of the protocol, plus a record of anything the client got wrong."""

    def __init__(self, login_version, username, password, forget_session_after=None, application=None):
        self.application = application or (lambda request: b'{"echo":' + request + b"}")
        self.login_version = login_version
        self.auth_hash = auth_hash(login_version, username, password)
        self.forget_session_after = forget_session_after
        self.errors = []
        self.handshakes = 0
        self.requests = 0
        self.session_id = None
        self.pending = None  # (local_seed, remote_seed) between handshake1 and handshake2
        self.key = self.iv = self.sig = self.seq = None

    def handshake1(self, body):
        if len(body) != 16:
            self.errors.append("handshake1 body was not a 16 byte seed")
            return 400, b"", None
        local_seed, remote_seed = body, os.urandom(16)
        if self.login_version == 2:
            proof = sha256(local_seed + remote_seed + self.auth_hash)
        else:
            proof = sha256(local_seed + self.auth_hash)
        self.pending = (local_seed, remote_seed)
        self.session_id = os.urandom(16).hex().upper()
        self.key = None
        return 200, remote_seed + proof, f"TP_SESSIONID={self.session_id};TIMEOUT=86400"

    def handshake2(self, body, cookie):
        if self.pending is None or cookie != f"TP_SESSIONID={self.session_id}":
            self.errors.append(f"handshake2 without a matching session cookie ({cookie!r})")
            return 403, b"", None
        local_seed, remote_seed = self.pending
        if self.login_version == 2:
            expected = sha256(remote_seed + local_seed + self.auth_hash)
        else:
            expected = sha256(remote_seed + self.auth_hash)
        if body != expected:
            self.errors.append("handshake2 proof did not match")
            return 403, b"", None

        seeds = local_seed + remote_seed + self.auth_hash
        self.key = sha256(b"lsk" + seeds)[:16]
        full_iv = sha256(b"iv" + seeds)
        self.iv = full_iv[:12]
        self.seq = int.from_bytes(full_iv[-4:], "big", signed=True)
        self.sig = sha256(b"ldk" + seeds)[:28]
        self.pending = None
        self.handshakes += 1
        return 200, b"", None

    def request(self, body, cookie, query):
        if self.forget_session_after is not None and self.requests == self.forget_session_after:
            # As a device does when it reboots: the session is gone, and the client has to notice
            self.forget_session_after = None
            self.key = None
            return 403, b"", None
        if self.key is None or cookie != f"TP_SESSIONID={self.session_id}":
            self.errors.append(f"request without an established session ({cookie!r})")
            return 403, b"", None

        self.seq += 1
        if query != f"seq={self.seq}":
            self.errors.append(f"expected seq={self.seq}, got {query!r}")
            return 400, b"", None
        packed_seq = struct.pack(">l", self.seq)
        if len(body) < 48 or body[:32] != sha256(self.sig + packed_seq + body[32:]):
            self.errors.append("request signature did not match")
            return 400, b"", None

        iv = self.iv + packed_seq
        request = aes_cbc(self.key, iv, body[32:], decrypt=True)
        ciphertext = aes_cbc(self.key, iv, self.application(request))
        self.requests += 1
        return 200, sha256(self.sig + packed_seq + ciphertext) + ciphertext, None


DEVICE_ID = "8006" + "A1B2C3" * 6  # 40 characters, as a real one is


class IotPlug:
    """A plug (or, with several outlets, a strip) speaking the original command set."""

    def __init__(self, outlets):
        self.strip = outlets > 1
        self.relays = [False] * outlets
        self.countdowns = [[] for _ in range(outlets)]
        self.problems = []

    def __call__(self, raw):
        request = json.loads(raw)
        context = request.pop("context", None)
        outlet = 0
        if context is not None:
            child_id = context["child_ids"][0]
            if not self.strip or len(context["child_ids"]) != 1 or not child_id.startswith(DEVICE_ID) or \
                    not child_id[len(DEVICE_ID):].isdigit() or int(child_id[len(DEVICE_ID):]) >= len(self.relays):
                self.problems.append(f"bad context {context}")
                return json.dumps({"err_code": -1}).encode()
            outlet = int(child_id[len(DEVICE_ID):])
        response = {}
        for module, commands in request.items():
            response[module] = {}
            for command, arguments in commands.items():
                if self.strip and context is None and command != "get_sysinfo":
                    self.problems.append(f"{command} sent to a strip without saying which outlet")
                response[module][command] = self.handle(module, command, arguments, outlet)
        return json.dumps(response).encode()

    def handle(self, module, command, arguments, outlet):
        if (module, command) == ("system", "get_sysinfo"):
            info = {"sw_ver": "1.1.0 Build 201016 Rel.175121", "hw_ver": "4.1", "model": "TEST(US)",
                    "deviceId": DEVICE_ID, "mic_type": "IOT.SMARTPLUGSWITCH", "mac": "AA:BB:CC:00:11:22",
                    "feature": "TIM", "rssi": -43, "err_code": 0}
            if self.strip:
                info["alias"] = "Strip"
                info["child_num"] = len(self.relays)
                # Newer firmware reports the full ID of each outlet. The firmware has to cope with that.
                info["children"] = [{"id": f"{DEVICE_ID}{index:02d}", "state": int(on), "alias": f"Outlet {index:02d}",
                                     "on_time": 0, "next_action": {"type": -1}}
                                    for index, on in enumerate(self.relays)]
            else:
                info.update({"alias": "Solo", "relay_state": int(self.relays[0]), "on_time": 0})
            return info
        if (module, command) == ("system", "set_relay_state"):
            self.relays[outlet] = bool(arguments["state"])
            return {"err_code": 0}
        if (module, command) == ("count_down", "delete_all_rules"):
            self.countdowns[outlet] = []
            return {"err_code": 0}
        if (module, command) == ("count_down", "add_rule"):
            if self.countdowns[outlet]:
                self.problems.append("countdown added without clearing the existing one")
                return {"err_code": -10, "err_msg": "table is full"}
            self.countdowns[outlet] = [arguments]
            return {"id": "7C90311A1CD3227F25C6001D88F7FC13", "err_code": 0}
        self.problems.append(f"unexpected command {module}.{command}")
        return {"err_code": -2, "err_msg": "member not support"}


class SmartPlug:
    """A plug (or, with several outlets, a strip) speaking the newer command set."""

    def __init__(self, outlets, existing_rule=False, countdown_supported=True):
        self.strip = outlets > 1
        self.relays = [False] * outlets
        self.countdowns = [[] for _ in range(outlets)]
        if existing_rule:  # As if a countdown had already been set up in the Kasa app
            self.countdowns[-1] = [{"delay": 300, "desired_states": {"on": True}, "enable": False, "id": "C1", "remain": 0}]
        self.countdown_supported = countdown_supported
        self.calls = []
        self.problems = []

    def child_id(self, outlet):
        return f"{DEVICE_ID}{outlet:02d}"

    def __call__(self, raw):
        request = json.loads(raw)
        if not isinstance(request.get("request_time_milis"), int) or not isinstance(request.get("terminal_uuid"), str):
            self.problems.append("request without request_time_milis/terminal_uuid")
        method, params = request["method"], request.get("params")
        if method == "control_child":
            ids = [self.child_id(outlet) for outlet in range(len(self.relays))]
            if not self.strip or params["device_id"] not in ids:
                self.problems.append(f"control_child for unknown outlet {params.get('device_id')}")
                return json.dumps({"error_code": -1001}).encode()
            inner = params["requestData"]
            reply = self.handle(inner["method"], inner.get("params"), ids.index(params["device_id"]))
            return json.dumps({"result": {"responseData": reply}, "error_code": 0}).encode()
        if self.strip and method not in ("get_device_info", "get_child_device_list"):
            self.problems.append(f"{method} sent to a strip without saying which outlet")
        return json.dumps(self.handle(method, params, 0)).encode()

    def handle(self, method, params, outlet):
        self.calls.append(method)
        nickname = lambda name: base64.b64encode(name.encode()).decode()
        if method == "get_device_info":
            info = {"device_id": DEVICE_ID, "fw_ver": "1.2.3 Build 240624 Rel.154806", "hw_ver": "1.0",
                    "ip": "127.0.0.1", "mac": "AA-BB-CC-00-11-22", "model": "TEST", "nickname": nickname("Solo"),
                    "rssi": -50, "type": "SMART.KASAPLUG"}
            if not self.strip:
                info.update({"device_on": self.relays[0], "on_time": 0, "auto_off_status": "off"})
            return {"result": info, "error_code": 0}
        if method == "get_child_device_list":
            start = params["start_index"]
            children = [{"device_id": self.child_id(index), "original_device_id": DEVICE_ID, "device_on": on,
                         "nickname": nickname(f"Outlet {index + 1:02d}"), "position": index + 1,
                         "category": "plug.powerstrip.sub-plug", "type": "SMART.KASAPLUG"}
                        for index, on in enumerate(self.relays)]
            # Hand them over two at a time, so that the firmware has to ask again for the rest
            return {"result": {"child_device_list": children[start:start + 2], "start_index": start,
                               "sum": len(children)}, "error_code": 0}
        if method == "set_device_info":
            self.relays[outlet] = params["device_on"]
            return {"error_code": 0}
        if method in ("add_countdown_rule", "edit_countdown_rule", "get_countdown_rules") and not self.countdown_supported:
            return {"error_code": -1010}
        rules = self.countdowns[outlet]
        if method == "get_countdown_rules":
            return {"result": {"countdown_rule_max_count": 1, "enable": any(rule["enable"] for rule in rules),
                               "rule_list": rules}, "error_code": 0}
        if method == "add_countdown_rule":
            if rules:
                return {"error_code": -1802}  # There is only room for one
            rules.append(dict(params, id="C1"))
            return {"result": {"id": "C1"}, "error_code": 0}
        if method == "edit_countdown_rule":
            if not rules or rules[0]["id"] != params.get("id"):
                return {"error_code": -1801}
            rules[0] = dict(params)
            return {"error_code": 0}
        self.problems.append(f"unexpected method {method}")
        return {"error_code": -1010}


def serve(device):
    class Handler(http.server.BaseHTTPRequestHandler):
        def do_POST(self):
            body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
            path, _, query = self.path.partition("?")
            cookie = self.headers.get("Cookie")
            if path == "/app/handshake1":
                status, reply, set_cookie = device.handshake1(body)
            elif path == "/app/handshake2":
                status, reply, set_cookie = device.handshake2(body, cookie)
            elif path == "/app/request":
                status, reply, set_cookie = device.request(body, cookie, query)
            else:
                device.errors.append(f"unexpected path {self.path}")
                status, reply, set_cookie = 404, b"", None

            self.send_response(status)
            if set_cookie:
                self.send_header("Set-Cookie", set_cookie)
            self.send_header("Content-Length", str(len(reply)))
            self.end_headers()
            self.wfile.write(reply)

        def log_message(self, *args):
            pass

    server = http.server.HTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server


def find_mbedtls():
    core = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio"))
    for candidate in sorted((core / "packages").glob("framework-espidf*/components/mbedtls/mbedtls")):
        if (candidate / "library/aes.c").is_file():
            return candidate
    raise SystemExit("mbedTLS sources missing; build a firmware target first to install ESP-IDF.")


def build(temporary):
    mbedtls = find_mbedtls()
    json_headers = next((path for path in (ROOT / ".pio/libdeps").glob("*/ArduinoJson/src")
                         if (path / "ArduinoJson.h").is_file()), None)
    if json_headers is None:
        raise SystemExit("Build a firmware target first to install ArduinoJson.")

    config = ['-DMBEDTLS_CONFIG_FILE="klap_test_mbedtls_config.h"', "-I", str(HERE / "shim/mbedtls_config"),
              "-I", str(mbedtls / "include"), "-I", str(mbedtls / "library")]
    objects = []
    for source in MBEDTLS_SOURCES:
        objects.append(str(Path(temporary) / (source + ".o")))
        subprocess.run([os.environ.get("CC", "cc"), "-O2", "-c", *config, str(mbedtls / "library" / source),
                        "-o", objects[-1]], check=True)

    compile_cxx = [os.environ.get("CXX", "c++"), "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror", "-pedantic",
                   *config, "-I", str(HERE / "shim"), "-I", str(ROOT / "src/tplink"), "-I", str(json_headers)]

    transport_test = Path(temporary) / "transport_test"
    subprocess.run([*compile_cxx, str(ROOT / "src/tplink/TPLinkKlap.cpp"), str(HERE / "test.cpp"), *objects,
                    "-o", str(transport_test)], check=True)

    # The worker normally re-reads devices (and retries failures) at a leisurely pace. Hurry it up.
    manager_test = Path(temporary) / "manager_test"
    subprocess.run([*compile_cxx, "-pthread", "-DKLAP_POLL_INTERVAL_MS=150", "-DKLAP_RESYNC_DELAY_MS=50",
                    "-DKLAP_UNREACHABLE_RETRY_MS=150", "-DKLAP_AUTH_RETRY_MS=150",
                    str(ROOT / "src/tplink/TPLinkKlap.cpp"), str(ROOT / "src/tplink/TPLinkKlapManager.cpp"),
                    str(HERE / "manager_test.cpp"), *objects, "-o", str(manager_test)], check=True)
    return transport_test, manager_test


def check_manager(binary, owner):
    """Have the firmware's worker find, read and switch simulated plugs and strips."""
    countdown_off_after_65s = {"delay": 65, "desired_states": {"on": False}, "enable": True, "remain": 65}
    scenarios = [
        # name, mode, protocol, login version, simulated device, extra checks on how it was left
        ("IOT plug", "control", "iot", 1, IotPlug(1), {}),
        ("IOT plug, newer login", "control", "iot", 2, IotPlug(1), {}),
        ("IOT strip", "control", "iot", 1, IotPlug(3), {}),
        ("SMART plug", "control", "smart", 2, SmartPlug(1), {"calls": {"add_countdown_rule": 1, "edit_countdown_rule": 1}}),
        ("SMART strip", "control", "smart", 2, SmartPlug(3), {"calls": {"add_countdown_rule": 1, "edit_countdown_rule": 1}}),
        ("SMART plug, countdown already set up in the app", "control", "smart", 2, SmartPlug(1, existing_rule=True),
         {"calls": {"add_countdown_rule": 1, "get_countdown_rules": 1, "edit_countdown_rule": 2}}),
        ("SMART plug without countdowns", "control", "smart", 2, SmartPlug(1, countdown_supported=False),
         {"countdown": []}),
        ("IOT plug, credentials corrected", "auth_recovery", "iot", 1, IotPlug(1), {"untouched": True}),
        ("SMART strip, credentials corrected", "auth_recovery", "smart", 2, SmartPlug(3), {"untouched": True}),
        ("unsupported encryption", "unsupported", "smart", 2, SmartPlug(1), {"untouched": True, "handshakes": 0}),
    ]

    for name, mode, protocol, version, plug, checks in scenarios:
        device = Device(version, *owner, application=plug)
        server = serve(device)
        try:
            completed = subprocess.run([str(binary), mode, protocol, str(server.server_address[1]), str(version),
                                        str(len(plug.relays)), *owner])
        finally:
            server.shutdown()
            server.server_close()

        problems = device.errors + plug.problems
        if completed.returncode != 0:
            problems.append(f"client exited with {completed.returncode}")
        if device.handshakes != checks.get("handshakes", 1):
            problems.append(f"device completed {device.handshakes} handshakes, expected {checks.get('handshakes', 1)}")

        if checks.get("untouched"):
            expected_relays = [False] * len(plug.relays)
            expected_countdowns = [[] for _ in plug.relays]
        else:
            # The test leaves the first and last outlets on, with a countdown to switch the last one off
            expected_relays = [index in (0, len(plug.relays) - 1) for index in range(len(plug.relays))]
            expected_countdowns = [[] for _ in plug.relays]
            if "countdown" in checks:
                expected_countdowns[-1] = checks["countdown"]
            elif protocol == "iot":
                expected_countdowns[-1] = [{"enable": 1, "delay": 65, "act": 0, "name": "take action"}]
            else:
                expected_countdowns[-1] = [dict(countdown_off_after_65s, id="C1")]
        if plug.relays != expected_relays:
            problems.append(f"relays left as {plug.relays}, expected {expected_relays}")
        if plug.countdowns != expected_countdowns:
            problems.append(f"countdowns left as {plug.countdowns}, expected {expected_countdowns}")
        for method, count in checks.get("calls", {}).items():
            if plug.calls.count(method) != count:
                problems.append(f"{method} called {plug.calls.count(method)} times, expected {count}")
        if problems:
            raise SystemExit(f"{name}: " + "; ".join(problems))


def main():
    if shutil.which("openssl") is None:
        raise SystemExit("The `openssl` command line tool is needed to simulate a Kasa device.")

    owner = ("Brewer@Example.com", "correct horse battery staple")
    scenarios = [
        # name, login version, the account the device expects, the account the controller was given, outcome, extras
        ("v1, owner's account", 1, owner, owner, "ok", {}),
        ("v2, owner's account", 2, owner, owner, "ok", {}),
        ("v1, never bound to an account", 1, ("", ""), ("", ""), "ok", {}),
        ("v2, never bound to an account, account configured anyway", 2, ("", ""), owner, "ok", {}),
        ("v1, device fell back to the setup account", 1, ("kasa@tp-link.net", "kasaSetup"), owner, "ok", {}),
        ("v2, device fell back to the setup account", 2, ("kasa@tp-link.net", "kasaSetup"), ("", ""), "ok", {}),
        ("v2, owner's e-mail with the setup password", 2, (owner[0], "kasaSetup"), owner, "ok", {}),
        ("v2, normalized e-mail with the setup password", 2, ("brewer@example.com", "kasaSetup"),
         (" Brewer@Example.com", owner[1]), "ok", {}),
        ("v2, device forgets the session", 2, owner, owner, "ok", {"forget_session_after": 2, "handshakes": 2}),
        ("v1, wrong password", 1, owner, (owner[0], "wrong"), "auth_failed", {"handshakes": 0}),
        ("v2, wrong password", 2, owner, (owner[0], "wrong"), "auth_failed", {"handshakes": 0}),
        ("v2 device, v1 client", 2, owner, owner, "auth_failed", {"client_version": 1, "handshakes": 0}),
    ]
    requests = 8

    with tempfile.TemporaryDirectory(prefix="brewpi-tplink-klap-") as temporary:
        binary, manager_binary = build(temporary)

        for name, version, device_account, client_account, outcome, extras in scenarios:
            device = Device(version, *device_account, forget_session_after=extras.get("forget_session_after"))
            server = serve(device)
            try:
                completed = subprocess.run([str(binary), str(server.server_address[1]),
                                            str(extras.get("client_version", version)), *client_account, outcome,
                                            str(requests)])
            finally:
                server.shutdown()
                server.server_close()

            expected_requests = requests if outcome == "ok" else 0
            problems = list(device.errors)
            if completed.returncode != 0:
                problems.append(f"client exited with {completed.returncode}")
            if device.requests != expected_requests:
                problems.append(f"device served {device.requests} requests, expected {expected_requests}")
            if device.handshakes != extras.get("handshakes", 1):
                problems.append(f"device completed {device.handshakes} handshakes, expected {extras.get('handshakes', 1)}")
            if problems:
                raise SystemExit(f"{name}: " + "; ".join(problems))

        # Nothing listening: this has to be reported as such, rather than as a rejection
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            closed_port = probe.getsockname()[1]
        if subprocess.run([str(binary), str(closed_port), "2", *owner, "unreachable", "2"]).returncode != 0:
            raise SystemExit("unreachable device: client did not report it as unreachable")

        check_manager(manager_binary, owner)

    print("TP-Link authenticated device regressions passed.")


if __name__ == "__main__":
    main()
