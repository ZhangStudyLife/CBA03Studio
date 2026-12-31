"""Run against an installed distribution. Only the simulated worker receives CAN commands."""
from contextlib import redirect_stderr, redirect_stdout
import ctypes
from io import StringIO
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

import cba03studio
import can
from cba03studio import transport
from cba03studio.__main__ import main
from cba03studio.api import MAX_REQUEST_CHARS, serve

DIST = Path(sys.argv.pop(1)).resolve()
SIMULATOR = Path(sys.argv.pop(1)).resolve()


class AutomationTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if SIMULATOR.name != "CBA03Link.exe" or SIMULATOR.parent.name != "tests" or not SIMULATOR.is_file():
            raise RuntimeError("Expected the CMake tests/simulated_link executable")
        cls.patch = patch.object(transport, "INSTALL", SIMULATOR.parent)
        cls.patch.start()
        cls.addClassCleanup(cls.patch.stop)

    def exe(self, *args, check=True):
        return subprocess.run([str(DIST / "CBA03Studio.exe"), *args], capture_output=True, encoding="utf-8",
                              check=check, timeout=25, cwd=DIST.parent)

    def test_executable_discovery(self):
        from rmc.version import __version__ as loaded_version
        contract = json.loads(self.exe("schema").stdout)
        live_schema = StringIO()
        with redirect_stdout(live_schema):
            self.assertEqual(main(["schema"]), 0)
        self.assertEqual(contract, json.loads(live_schema.getvalue()))
        self.assertEqual(contract["api_version"], 1)
        self.assertEqual(contract["rmc_version"], loaded_version)
        self.assertTrue({"bench", "api", "script", "session", "scan", "shell", "liveplotter", "restore", "firmware"}
                        <= contract["commands"].keys())
        self.assertIn("--build", self.exe("firmware", "--help").stdout)
        self.assertNotEqual(self.exe("firmware", "--build", "main", check=False).returncode, 0)
        self.assertNotIn("flash", contract["commands"])
        self.assertIn("--protocol", self.exe("get", "--help").stdout)
        self.assertIn("--enable", self.exe("motion", "--help").stdout)
        self.assertIn("--profile", self.exe("bench", "--help").stdout)
        self.assertIn("schema", self.exe("--help").stdout)
        self.assertNotEqual(self.exe("unknown-command", check=False).returncode, 0)
        invalid = subprocess.run([str(DIST / "CBA03Studio.exe"), "api"], input='{"id":5,"method":"unknown"}\n',
                                 capture_output=True, encoding="utf8", check=True, timeout=10)
        self.assertEqual(json.loads(invalid.stdout)["id"], 5)
        self.assertIn("error", json.loads(invalid.stdout))

    def test_native_session_options(self):
        for args, node in ((["session"], 1), (["--can-id", "2", "session"], 2),
                           (["session", "--can-id", "3"], 3)):
            with patch("cba03studio.__main__.subprocess.call", return_value=0) as run:
                self.assertEqual(main(args), 0)
                self.assertEqual(run.call_args.args[0][1:], [str(node), "1000000", "0", "auto-app"])
        with patch("cba03studio.__main__.subprocess.call") as run, patch("cba03studio.__main__.bench") as bench:
            for args in (["--protocol", "legacy", "bench"], ["--fd", "session"], ["--channel", "1", "session"]):
                with self.assertRaises(SystemExit), redirect_stderr(StringIO()):
                    main(args)
            run.assert_not_called()
            bench.assert_not_called()

    def test_standalone_python(self):
        with tempfile.TemporaryDirectory() as folder:
            script = Path(folder) / "用户 script.py"
            (Path(folder) / "sibling.py").write_text("value = 7\n", encoding="utf-8")
            script.write_text("import cba03studio, rmc, IPython, tkinter, matplotlib.backends.backend_tkagg, sys\n"
                              "import sibling\n"
                              "assert sys.flags.no_user_site and sibling.value == 7\n"
                              "assert tkinter.Tcl().eval('info patchlevel')\n"
                              "print(cba03studio.API_VERSION, sys.argv[1])", encoding="utf-8")
            self.assertEqual(self.exe("script", str(script), "两个 节点").stdout.strip(), "1 两个 节点")

    def test_packaged_imagemath(self):
        from PIL import Image, ImageMath, _imagingmath
        self.assertTrue(Path(_imagingmath.__file__).resolve().is_relative_to(DIST / "runtime"))
        for mode in ("I", "F", "L"):
            image = Image.new(mode, (17, 9), 4)
            result = ImageMath.lambda_eval(lambda args: (args["a"] + 3) * 2, a=image)
            self.assertEqual(result.getpixel((4, 2)), 14)

    def test_deployed_icu_data(self):
        # Read through ICU's own loader, not just the on-disk PE header.
        for data in DIST.glob("libicudt*.dll"):
            major = data.stem.removeprefix("libicudt")
            with os.add_dll_directory(str(DIST)):
                library = ctypes.CDLL(str(DIST / f"libicuuc{major}.dll"))
                version = (ctypes.c_uint8 * 4)()
                status = ctypes.c_int32()
                read = getattr(library, f"u_getDataVersion_{major}")
                read.argtypes = (ctypes.POINTER(ctypes.c_uint8), ctypes.POINTER(ctypes.c_int32))
                read.restype = None
                read(version, ctypes.byref(status))
                self.assertLessEqual(status.value, 0)
                self.assertEqual(version[0], int(major))

    def test_native_cli_without_python(self):
        # No runtime directory and no physical adapter in this isolated deployment.
        with tempfile.TemporaryDirectory() as folder:
            app = Path(folder) / "CBA03Studio.exe"
            shutil.copy2(DIST / app.name, app)
            shutil.copy2(SIMULATOR, app.with_name(SIMULATOR.name))
            (app.parent / "automation").mkdir()
            shutil.copy2(DIST / "automation/schema.json", app.parent / "automation")
            env = dict(os.environ, PATH=str(DIST) + os.pathsep + os.environ["PATH"])
            self.assertEqual(json.loads(subprocess.check_output([app, "schema"], env=env, timeout=10)),
                             json.loads(self.exe("schema").stdout))
            for args in (["session", "--can-id", "7"], ["--can-id", "7", "session", "--rate", "5000000"]):
                with subprocess.Popen([app, *args], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                      stderr=subprocess.PIPE, creationflags=subprocess.CREATE_NO_WINDOW) as link:
                    link.stdin.write(b'{"op":"read","name":"config.can_id"}\n')
                    link.stdin.flush()
                    for _ in range(100):
                        line = link.stdout.readline()
                        if line.startswith(b"CBA ") and json.loads(line[4:]).get("event") == "value":
                            self.assertEqual(json.loads(line[4:])["value"], "7")
                            break
                    else:
                        self.fail("Native session did not forward the CAN read")
                    _, errors = link.communicate(b'{"op":"quit"}\n', timeout=5)
                    self.assertEqual(link.returncode, 0, errors)
            result = subprocess.run([app, "session", "--mode", "boot"], input="invalid\n",
                                    text=True, encoding="utf8", env=env, capture_output=True, timeout=12)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('"event":"fatal"', result.stdout)

    def test_multi_node_requests(self):
        messages = [{"id": 1, "method": "set", "node": 2, "params": {"name": "config.gr", "value": 8}},
                    {"id": 2, "method": "get", "node": 1, "params": {"name": "config.gr"}},
                    {"id": 3, "method": "get", "node": 2, "params": {"name": "config.gr"}},
                    {"id": 4, "method": "get", "params": {"name": "missing"}},
                    {"id": 5, "method": "get", "node": 2, "params": {"name": "config.can_id"}}]
        stream = StringIO("invalid\n" + "\n".join(map(json.dumps, messages)))
        output = StringIO()
        with patch.object(transport.subprocess, "Popen", wraps=subprocess.Popen) as open_worker:
            serve(stream, output)
            self.assertEqual(open_worker.call_count, 1)
        results = list(map(json.loads, output.getvalue().splitlines()))
        self.assertIn("error", results[0])
        self.assertEqual([r["result"] for r in results[1:4]], [8, 9, 8])
        self.assertIn("error", results[4])
        self.assertEqual(results[5], {"id": 5, "result": 2})

    def test_protocol_specific_api_trees(self):
        for protocol, endpoint in (("cyberbeast", "telemetry.test"), ("legacy", "telemetry.position"),
                                   ("canopen", "od.x1000.device_type")):
            source, sink = StringIO('{"id":1,"method":"tree"}\n'), StringIO()
            with self.subTest(protocol=protocol), patch.object(sys, "stdin", source), redirect_stdout(sink):
                self.assertEqual(main(["api", "--protocol", protocol]), 0)
                entries = json.loads(sink.getvalue())["result"]
                self.assertIn(endpoint, {entry["name"] for entry in entries})

    def test_bad_requests_do_not_reach_can_or_break_the_next_line(self):
        bad = '{"id":1,"method":"get","params":{"name":"' + 'x' * (MAX_REQUEST_CHARS * 3) + '"}}'
        lines = [bad, '{"id":NaN,"method":"tree"}', '{"id":1e400,"method":"info"}',
                 '{"id":7,"method":"unknown"}']
        sink = StringIO()
        with patch.object(cba03studio.Network, "node") as open_node:
            serve(StringIO("\n".join(lines)), sink)
            open_node.assert_not_called()
        results = list(map(json.loads, sink.getvalue().splitlines()))
        self.assertEqual(len(results), len(lines))
        self.assertTrue(all("error" in item for item in results))
        self.assertEqual(results[-1]["id"], 7)

    def test_receive_overflow_does_not_kill_the_transport(self):
        frame = can.Message(arbitration_id=(5 << 26) | (0x46 << 18) | (1 << 10) | (254 << 2),
                            is_extended_id=True, data=bytes(8))
        with patch.object(transport, "RX_QUEUE_LIMIT", 1), transport.StudioBus() as bus:
            bus.send(frame, timeout=1)
            bus.send(frame, timeout=1)
            with bus._rx_ready:
                self.assertTrue(bus._rx_ready.wait_for(lambda: bus._overrun, 2))
            with self.assertRaisesRegex(can.CanOperationError, "overflow"):
                bus.recv(1)
            self.assertIsNone(bus.recv(0))
            bus.send(frame, timeout=1)
            self.assertEqual((bus.recv(1).arbitration_id >> 18) & 255, 0x46)
        with self.assertRaises(can.CanOperationError):
            bus.send(frame, timeout=1)

    def test_rmc_commands_over_fd(self):
        output = StringIO()
        with redirect_stdout(output):
            self.assertEqual(main(["--can-id", "2", "get", "config.can_id", "--fd"]), 0)
        self.assertEqual(output.getvalue().strip(), "2")
        with cba03studio.connect(node_id=2, fd=True) as dev:
            self.assertEqual(dev.config.gr, 9)

    def enable_trace(self, link):
        link.stdin.write(b'{"op":"trace","enabled":true}\n')
        link.stdin.flush()
        for _ in range(100):
            line = link.stdout.readline()
            if line.startswith(b"CBA ") and json.loads(line[4:]).get("op") == "trace":
                return
        self.fail("Simulator did not enable trace")

    def test_stop_on_disconnect(self):
        for commands, expected in ((("stop", "quit"), 0x63), (("estop", "stop", "quit"), 0xc0), (("estop",), 0xc0)):
            with self.subTest(commands=commands), subprocess.Popen(
                    [str(SIMULATOR), "1", "1000000", "0", "app"],
                    stdin=subprocess.PIPE, stdout=subprocess.PIPE, creationflags=subprocess.CREATE_NO_WINDOW) as link:
                self.enable_trace(link)
                # The GUI closes the pipe immediately after writing quit.
                payload = "".join(json.dumps({"op": op}) + "\n" for op in commands)
                out, _ = link.communicate(payload.encode(), timeout=5)
                self.assertEqual(link.returncode, 0)
                events = [json.loads(line[4:]) for line in out.splitlines() if line.startswith(b"CBA ")]
                sent = [(int(e["id"], 16) >> 18) & 255 for e in events if e.get("dir") == "TX"]
                self.assertIn(expected, sent)

    def test_estop_with_stalled_output(self):
        with subprocess.Popen([str(SIMULATOR), "1", "1000000", "0", "app"], stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, creationflags=subprocess.CREATE_NO_WINDOW) as link:
            self.enable_trace(link)
            time.sleep(.2)  # Leave the stdout pipe full while the worker receives estop.
            link.stdin.write(b'{"op":"estop"}\n')
            link.stdin.flush()
            time.sleep(.5)
            resumed_ms = time.time_ns() // 1_000_000
            out, _ = link.communicate(b'{"op":"quit"}\n', timeout=5)
            events = [json.loads(line[4:]) for line in out.splitlines() if line.startswith(b"CBA ")]
            stops = [e for e in events if e.get("dir") == "TX" and ((int(e["id"], 16) >> 18) & 255) == 0xc0]
            self.assertEqual(len(stops), 1)
            self.assertLess(stops[0]["timeMs"], resumed_ms - 100)
            self.assertTrue(any(e["event"] == "done" and e.get("op") == "estop" for e in events))
            self.assertEqual(link.returncode, 0)

    def test_bench(self):
        self.assertFalse(cba03studio.bench()["enabled"])
        for profile in ("hold", "sine", "step"):
            with self.subTest(profile=profile):
                output = StringIO()
                with redirect_stdout(output):
                    self.assertEqual(main(["bench", "--enable", "--profile", profile, "--duration", ".16",
                                           "--rate", "40", "--json"]), 0)
                report = json.loads(output.getvalue())
                self.assertGreater(report["samples"], 0)
                self.assertGreater(report["servo"]["sent"], 0)
                self.assertGreaterEqual(report["max_abs_error_rad"], report["mean_abs_error_rad"])
        with self.assertRaises(ValueError):
            cba03studio.bench(duration=float("nan"))

    def test_bench_refuses_unsafe_state_without_clearing_faults(self):
        from rmc.device import Device
        from rmc.errors import EpError
        read = Device.read
        for endpoint, value in (("config.pre_calibrated", False), ("telemetry.fault", 2), ("telemetry.mode", 2),
                                ("config.can_timeout", 0), ("config.p_max", float("nan")),
                                ("config.kp_max", 0), ("config.kt", 0)):
            def override(dev, name):
                return value if name == endpoint else read(dev, name)
            with self.subTest(endpoint=endpoint), patch.object(Device, "read", override), patch.object(Device, "call") as call:
                with self.assertRaises((ValueError, EpError)):
                    cba03studio.bench(enable=True, mode="mit", duration=.1)
                call.assert_not_called()
        with patch.object(Device, "write") as write, self.assertRaises(ValueError):
            cba03studio.bench(enable=True, can_timeout=0)
        write.assert_not_called()

    def test_bench_rechecks_position_on_enable_and_returns_to_idle(self):
        from rmc.device import Device
        original_read, original_call = Device.read, Device.call
        positions = iter((0., 150.))
        actions = []
        def read(dev, name):
            return next(positions) if name == "telemetry.position" else original_read(dev, name)
        def record(dev, name, **kwargs):
            actions.append(name)
            return original_call(dev, name, **kwargs)
        with patch.object(Device, "read", read), patch.object(Device, "call", record), self.assertRaises(ValueError):
            cba03studio.bench(enable=True, duration=.1)
        self.assertEqual(actions, ["action.motor_mode", "action.idle_mode"])

    def test_feedback_timeout_returns_to_idle(self):
        from rmc.device import Device
        from rmc.errors import EpError
        from rmc.realtime import CyberBeastMaster
        calls = []
        call = Device.call
        def record(dev, name, **kwargs):
            calls.append(name)
            return call(dev, name, **kwargs)
        with patch.object(Device, "call", record), patch.object(CyberBeastMaster, "state", return_value=None):
            with self.assertRaisesRegex(EpError, "feedback"):
                cba03studio.bench(enable=True, duration=1)
        self.assertEqual(calls[-1], "action.idle_mode")


if __name__ == "__main__":
    unittest.main()
