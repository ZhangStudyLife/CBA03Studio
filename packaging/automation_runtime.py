"""Assemble an offline CPython runtime from the Windows build interpreter and pinned wheels."""
import argparse
import base64
import csv
import hashlib
import importlib.util
import os
from pathlib import Path
import py_compile
import shutil
import struct
import subprocess
import sys
import sysconfig
import tarfile
import tempfile
import zipfile

from third_party import download

ROOT = Path(__file__).resolve().parents[1]


def backport_imagemath(runtime, work):
    """Rebuild just Pillow 13.0.0's affected extension until the patched Windows wheel is available."""
    files = ["LICENSE", "src/_imagingmath.c"]
    files.extend(f"src/libImaging/{name}.h" for name in ("Imaging", "ImPlatform", "Mode", "Arrow", "ImagingUtils"))
    archive = work / "pillow-13.0.0.tar.gz"
    patch = work / "upstream.patch"
    download("https://files.pythonhosted.org/packages/ce/a4/9cc30690a394a8305e8be4c9036aa16d0dfddadd09079860b582f562496d/pillow-13.0.0.tar.gz", archive)
    download("https://github.com/python-pillow/Pillow/commit/f1d7ae17507a9131ee5f7599dd045a6ef4d40e08.patch", patch)
    for path, expected in (
            (archive, "cdcd1ba258178f7356d74170c9a81ba4eab6a5d55748bc402a5a2a6fe6be3510"),
            (patch, "53975af1d4e10057ac91a745343b91dc259d60ce4ee101f68459c107fedce035")):
        with path.open("rb") as stream:
            if hashlib.file_digest(stream, "sha256").hexdigest() != expected:
                raise RuntimeError(f"Unexpected Pillow input: {path.name}")
    with tarfile.open(archive) as source:
        for name in files:
            target = work / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(source.extractfile("pillow-13.0.0/" + name).read())
    # Apply inside a disposable repository, isolated from the Studio checkout.
    subprocess.run(["git", "init", "-q"], cwd=work, check=True)
    subprocess.run(["git", "-c", "core.autocrlf=false", "apply", "--include=src/_imagingmath.c", patch.name],
                   cwd=work, check=True)
    expected = "d697d3af7939a965bd9d1d8778b4e5a65d9393cbaa9b74f8146e1f6a3de7d1dc"
    if hashlib.sha256((work / "src/_imagingmath.c").read_bytes()).hexdigest() != expected:
        raise RuntimeError("Pillow security backport did not match the reviewed source")
    base = Path(sys.base_prefix)
    module = runtime / "Lib/site-packages/PIL" / ("_imagingmath" + sysconfig.get_config_var("EXT_SUFFIX"))
    if not module.is_file() or not (module.parents[1] / "pillow-13.0.0.dist-info").is_dir():
        raise RuntimeError("Review the ImageMath backport for the new Pillow version")
    subprocess.run(["gcc", "-Os", "-s", "-shared", "-fwrapv", "-I" + str(base / "include"), "-Isrc",
                    "src/_imagingmath.c", base / "libs/python312.lib", "-o", module], cwd=work, check=True)
    with zipfile.ZipFile(runtime / "pillow-imagemath-source.zip", "w", zipfile.ZIP_DEFLATED) as bundle:
        for name in files:
            bundle.write(work / name, name)


def trim_wheels(site):
    # Only the disposable pip staging tree is modified. Keep testing APIs, stubs and licenses.
    for folder, dirs, _ in site.walk():
        dirs[:] = [name for name in dirs if not name.endswith(".dist-info")]
        if "tests" in dirs:
            dirs.remove("tests")
            shutil.rmtree(folder / "tests")
    for source in (site / "fontTools").rglob("*.c"):
        if source.with_suffix(sysconfig.get_config_var("EXT_SUFFIX")).is_file():
            source.unlink()
    # pip's Windows console wrappers embed the build host's absolute python.exe path.
    for launcher in (site / "bin").glob("*.exe"):
        launcher.unlink()

    # pip --target puts scripts and shared data directly under site-packages.
    for record in site.glob("*.dist-info/RECORD"):
        with record.open(encoding="utf-8", newline="") as stream:
            rows = list(csv.reader(stream))
        with record.open("w", encoding="utf-8", newline="") as stream:
            writer = csv.writer(stream)
            for row in rows:
                row[0] = row[0].removeprefix("../../")
                if (site / row[0]).is_file():
                    if row[0].startswith("PIL/_imagingmath.") and row[0].endswith(".pyd"):
                        content = (site / row[0]).read_bytes()
                        digest = base64.urlsafe_b64encode(hashlib.sha256(content).digest()).decode().rstrip("=")
                        row[1:] = ["sha256=" + digest, str(len(content))]
                    writer.writerow(row)


def precompile_cli(runtime):
    # Probe the bundled interpreter so only modules used at CLI startup get a bytecode cache.
    probe = ("import can, importlib.metadata, rmc.cli, sys\n"
             "for mod in tuple(sys.modules.values()): print(getattr(mod, '__file__', ''))")
    modules = subprocess.check_output([runtime / "python.exe", "-B", "-s", "-X", "utf8", "-c", probe], encoding="utf-8")
    for path in set(map(Path, modules.splitlines())):
        if path.suffix == ".py" and path.is_relative_to(runtime):
            # ZIP extraction and installation can round timestamps. Check source hashes instead.
            py_compile.compile(str(path), dfile=str(path.relative_to(runtime)), doraise=True,
                               invalidation_mode=py_compile.PycInvalidationMode.CHECKED_HASH)


def remove_local_bytecode(source, output):
    # IPython/Jedi workers can create timestamp caches containing the developer's absolute paths.
    for pyc in output.rglob("*.pyc"):
        packaged = source / pyc.relative_to(output)
        if pyc.parent.name != "__pycache__" or packaged.exists():
            continue
        try:
            module = Path(importlib.util.source_from_cache(str(packaged)))
        except ValueError:
            continue
        if module.is_file() and pyc.resolve().is_relative_to(output):
            pyc.unlink()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dist", type=Path)
    args = parser.parse_args()
    if os.name != "nt" or sys.version_info[:2] != (3, 12) or struct.calcsize("P") != 8:
        parser.error("Use CPython 3.12 x64 with Tcl/Tk installed")
    base = Path(sys.base_prefix)
    lock = ROOT / "automation/requirements.txt"
    compiler = subprocess.check_output(["gcc", "-v"], stderr=subprocess.STDOUT)
    key = hashlib.sha256(lock.read_bytes() + Path(__file__).read_bytes() + sys.version.encode() + compiler).hexdigest()[:16]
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
                                                              "idlelib", "ensurepip", "_test*.pyd", "_ctypes_test.pyd",
                                                              "*.lib"))
            (runtime / "python312._pth").write_text(
                ".\nDLLs\nLib\nLib/site-packages\n../automation\nimport site\n", encoding="ascii")
            subprocess.run([sys.executable, "-m", "pip", "--disable-pip-version-check", "install",
                            "--target", str(runtime / "Lib/site-packages"), "--no-compile",
                            "--only-binary=:all:", "--no-deps", "-r", str(lock)], check=True)
            backport_imagemath(runtime, Path(temp))
            trim_wheels(runtime / "Lib/site-packages")
            precompile_cli(runtime)
            (runtime / "studio-runtime.txt").write_text(key, encoding="ascii")
            try:
                runtime.rename(cache)
            except FileExistsError:
                if not cache.is_dir():
                    raise
    dest = args.dist.resolve() / "runtime"
    marker = dest / "studio-runtime.txt"
    owned = dest / ".studio-owned"
    if dest.is_symlink() or dest.is_junction() or (dest.exists() and not (owned.is_file() or marker.is_file())):
        raise RuntimeError(f"Unrecognized runtime directory: {dest}")
    current = marker.is_file() and marker.read_text(encoding="ascii") == key
    dest.mkdir(parents=True, exist_ok=True)
    owned.touch()
    if current:
        remove_local_bytecode(cache, dest)
    # A changed dependency set requires a mirror. Otherwise just restore missing or changed files.
    code = subprocess.run(["robocopy", str(cache), str(dest), "/E" if current else "/MIR", "/XJ", "/MT:4",
                           "/NFL", "/NDL", "/NJH", "/NJS", "/NP", "/R:1", "/W:1",
                           "/XF", ".studio-owned", "studio-runtime.txt"]).returncode
    if code >= 8:
        raise RuntimeError(f"Copying automation runtime failed: {code}")
    marker.write_text(key, encoding="ascii")
    package = ROOT / "automation/cba03studio"
    output = dest.parent / "automation/cba03studio"
    remove_local_bytecode(package, output)
    shutil.copytree(package, output, dirs_exist_ok=True, ignore=shutil.ignore_patterns("__pycache__"))
    # Generate from the deployed parser and SDK, including after source-only changes.
    schema = subprocess.check_output([dest / "python.exe", "-B", "-s", "-X", "utf8", "-m", "cba03studio", "schema"])
    (output.parent / "schema.json").write_bytes(schema.rstrip() + b"\n")


if __name__ == "__main__":
    main()
