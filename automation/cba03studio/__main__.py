import argparse
from importlib.metadata import version
import json
from pathlib import Path
import runpy
import subprocess
import sys

from rmc import cli
from rmc.errors import EpError

from . import API_VERSION, bench
from .api import METHODS, serve
from .transport import INSTALL

SESSION = {
    "read": ["name"], "write": ["name", "value"], "action": ["name"], "watch": ["names"],
    "trace": ["enabled"], "backup": [], "restore": ["values"], "upgrade": ["path", "sha256?"],
    "legacy": ["opcode", "a", "b", "hex"], "start": ["mode", "values"], "update": ["mode", "values"],
    "pulse": [], "stop": [], "estop": [], "quit": [],
}


def parser():
    root = cli.build_parser()
    root.prog = "CBA03Studio.exe"
    root.description = ("CBA03 Studio | 无参数打开工作台。CLI 默认使用本版本的 USB-CAN 适配器。\n"
                        "Agents: run 'schema' for the JSON contract; '<command> --help' for options.\n"
                        "Python: run 'script FILE.py', or import cba03studio with runtime/python.exe.")
    root.epilog = None
    commands = next(action for action in root._actions if isinstance(action, argparse._SubParsersAction))
    # Studio routes firmware writes through Link's image, board and bootloader checks.
    # Do not expose a second OTA path that can skip verification or erase the configuration pages.
    vendor_maintenance = {"flash", "recover", "factory-reset", "reset-config", "erase-config"}
    for name in vendor_maintenance:
        commands.choices.pop(name)
    commands._choices_actions[:] = [a for a in commands._choices_actions if a.dest not in vendor_maintenance]
    commands.add_parser("schema", help="Print the versioned CLI and JSONL API contract (offline)")
    firmware = commands.add_parser("firmware", help="Check official CBA03 source or build a local BIN without CAN")
    firmware.add_argument("--build", metavar="COMMIT", help="Full commit from a previous check")
    firmware.add_argument("--output", type=Path, help="New .bin file for the locally built application")
    common = argparse.ArgumentParser(add_help=False)
    cli._add_connection_args(common, suppress=True)
    commands.add_parser("api", parents=[common], help="Persistent multi-node CAN JSONL requests on stdin/stdout")
    script = commands.add_parser("script", help="Run a Python script with the bundled Studio SDK and RMC")
    script.add_argument("file")
    script.add_argument("args", nargs=argparse.REMAINDER)
    session = commands.add_parser("session", help="Native Studio JSONL session: telemetry, legacy, control and OTA")
    session.add_argument("--can-id", type=int, default=argparse.SUPPRESS)
    session.add_argument("--rate", type=int, default=1000000, help="Classic bitrate or FD data bitrate")
    session.add_argument("--mode", choices=("auto-app", "auto-legacy", "boot", "scan"), default="auto-app")
    commands.choices["bench"].add_argument("--json", action="store_true", help="Write the measured report as JSON")
    commands.choices["bench"].add_argument("--position-range", type=float, choices=(1., 12.5),
                                           help="Firmware position scale when config.p_max is zero (rad)")
    help_command = commands.add_parser("help", help="Show help for Studio or one command")
    help_command.add_argument("command", nargs="?", choices=sorted(commands.choices))
    for name, sub in commands.choices.items():
        sub.prog = root.prog + " " + name
    for group in [root, *commands.choices.values()]:
        for arg in group._actions:
            if arg.dest == "interface":
                arg.help = "CAN backend: studio (default), slcan, pcan, socketcan or a python-can backend"
            elif arg.dest == "channel":
                arg.help = "CAN channel: 0 for Studio, COMx for slcan, can0 for SocketCAN"
    return root, commands


def schema(commands):
    def describe(arg):
        entry = {"name": arg.dest, "flags": arg.option_strings, "required": arg.required,
                 "help": arg.help or "", "nargs": arg.nargs}
        if arg.choices:
            entry["choices"] = list(arg.choices)
        if arg.type:
            entry["type"] = arg.type.__name__
        elif isinstance(arg, argparse._StoreTrueAction):
            entry["type"] = "boolean"
        if arg.default != argparse.SUPPRESS:
            entry["default"] = arg.default
        return entry
    return {"api_version": API_VERSION, "studio_version": (INSTALL / "automation/version.txt").read_text().strip(),
            "rmc_version": version("robotmc"), "default_can": {"interface": "studio", "channel": "0",
            "bitrate": 1000000, "can_id": 1}, "commands": {
                name: [describe(a) for a in sub._actions if a.dest != "help"] for name, sub in commands.choices.items()},
            "api": {"encoding": "UTF-8 JSON Lines", "methods": METHODS,
                    "request": {"id": 1, "node": 2, "method": "get", "params": {"name": "config.i_max"}},
                    "success": {"id": 1, "result": 12}, "failure": {"id": 1, "error": "message"}},
            "session": {"request_key": "op", "event_key": "event", "operations": SESSION,
                        "documentation": "automation/INTERFACES.md"},
            "python": {"interpreter": "runtime/python.exe", "module": "cba03studio",
                       "exports": ["connect", "Network", "bench"], "manufacturer_sdk": "rmc"}}


def main(argv):
    root, commands = parser()
    if argv in (["--version"], ["version"]):
        print("CBA03 Studio", (INSTALL / "automation/version.txt").read_text().strip(), "| robotmc", version("robotmc"))
        return 0
    args = root.parse_args(argv)
    if args.cmd == "help":
        (commands.choices[args.command] if args.command else root).print_help()
        return 0
    if not 1 <= getattr(args, "can_id", 1) <= 127:
        root.error("CAN node must be from 1 to 127")
    if args.cmd == "schema":
        print(json.dumps(schema(commands), ensure_ascii=False))
        return 0
    if args.cmd == "firmware":
        from .firmware import run
        print(json.dumps(run(args.build, args.output), ensure_ascii=False))
        return 0
    if args.cmd == "script":
        path = Path(args.file).resolve()
        sys.path.insert(0, str(path.parent))
        sys.argv = [str(path), *args.args]
        runpy.run_path(str(path), run_name="__main__")
        return 0
    if args.cmd == "session":
        if args.rate <= 0:
            root.error("Invalid bitrate")
        fd = args.rate > 1000000
        rate = 500000 if args.mode == "boot" else 1000000 if fd else args.rate
        data = args.rate if fd and args.mode != "boot" else 0
        if (getattr(args, "interface", "studio") != "studio" or getattr(args, "channel", "0") != "0"
                or getattr(args, "usb", False) or getattr(args, "port", None)):
            root.error("session uses the Studio adapter on channel 0")
        if any(hasattr(args, key) for key in ("bitrate", "fd", "data_bitrate", "protocol", "master_id")):
            root.error("session uses --mode and --rate for protocol and CAN rate")
        return subprocess.call([str(INSTALL / "CBA03Link.exe"), str(getattr(args, "can_id", 1)),
                                str(rate), str(data), args.mode])
    defaults = []
    if not getattr(args, "interface", None):
        defaults = ["--interface", "studio"]
        args.interface = "studio"
    if args.interface == "studio" and not getattr(args, "channel", None):
        defaults += ["--channel", "0"]
        args.channel = "0"
    if args.cmd in ("api", "bench"):
        if getattr(args, "port", None) or getattr(args, "usb", False):
            root.error(args.cmd + " requires CAN")
        kwargs = cli.connection_kwargs(args)
        if args.cmd == "api":
            serve(sys.stdin, sys.stdout, **kwargs)
        else:
            if kwargs.pop("protocol") != "cyberbeast":
                root.error("bench requires the CyberBeast protocol")
            options = {name: getattr(args, name) for name in ("enable", "profile", "amplitude", "period", "duration",
                       "rate", "mode", "kp", "kd", "input_mode", "can_timeout", "save", "position_range")}
            result = bench(**kwargs, **options)
            print(json.dumps(result, ensure_ascii=False, indent=None if args.json else 2, allow_nan=False))
        return 0
    return cli.main(defaults + argv)


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except KeyboardInterrupt:
        sys.exit(130)
    except (ValueError, OSError, EpError, subprocess.TimeoutExpired) as exc:
        print(str(exc), file=sys.stderr)
        sys.exit(2)
