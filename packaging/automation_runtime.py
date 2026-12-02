"""Assemble an offline CPython runtime from the Windows build interpreter and pinned wheels."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dist", type=Path)
    args = parser.parse_args()
    if os.name != "nt" or sys.version_info[:2] != (3, 12) or struct.calcsize("P") != 8:
        parser.error("Use CPython 3.12 x64 with Tcl/Tk installed")
    base = Path(sys.base_prefix)
    lock = ROOT / "automation/requirements.txt"
    key = hashlib.sha256(lock.read_bytes() + Path(__file__).read_bytes() + sys.version.encode()).hexdigest()[:16]
    cache = ROOT / "build" / ("automation-" + key)
    if not cache.exists():
        with tempfile.TemporaryDirectory(dir=cache.parent) as temp:
            runtime = Path(temp) / "runtime"
            runtime.mkdir()
            for name in ("python.exe", "python3.dll", "python312.dll", "vcruntime140.dll",
                         "vcruntime140_1.dll", "LICENSE.txt"):
                shutil.copy2(base / name, runtime)
            for name in ("DLLs", "tcl", "Lib"):
                shutil.copytree(base / name, runtime / name,
                                ignore=shutil.ignore_patterns("__pycache__", "site-packages", "test", "tests",
                                                              "idlelib", "ensurepip", "_test*.pyd"))
            (runtime / "python312._pth").write_text(
                ".\nDLLs\nLib\nLib/site-packages\n../automation\nimport site\n", encoding="ascii")
            subprocess.run([sys.executable, "-m", "pip", "--disable-pip-version-check", "install",
                            "--target", str(runtime / "Lib/site-packages"), "--no-compile",
                            "--only-binary=:all:", "--no-deps", "-r", str(lock)], check=True)
            (runtime / "studio-runtime.txt").write_text(key, encoding="ascii")
            try:
                runtime.rename(cache)
            except FileExistsError:
                if not cache.is_dir():
                    raise
    dest = args.dist.resolve() / "runtime"
    marker = dest / "studio-runtime.txt"
    if not marker.exists() or marker.read_text(encoding="ascii") != key:
        owned = dest / ".studio-owned"
        if dest.exists() and not (owned.is_file() or marker.is_file()):
            raise RuntimeError(f"Unrecognized runtime directory: {dest}")
        dest.mkdir(parents=True, exist_ok=True)
        owned.touch()
        # Mirror only the build-owned interpreter directory so removed wheels cannot survive a rebuild.
        code = subprocess.run(["robocopy", str(cache), str(dest), "/MIR", "/NFL", "/NDL",
                               "/NJH", "/NJS", "/NP", "/R:1", "/W:1",
                               "/XF", ".studio-owned", "studio-runtime.txt"]).returncode
        if code >= 8:
            raise RuntimeError(f"Copying automation runtime failed: {code}")
        marker.write_text(key, encoding="ascii")
    shutil.copytree(ROOT / "automation/cba03studio", dest.parent / "automation/cba03studio",
                    dirs_exist_ok=True, ignore=shutil.ignore_patterns("__pycache__"))


if __name__ == "__main__":
    main()
