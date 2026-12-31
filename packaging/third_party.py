"""Inventory the exact MSYS2 runtime files and archive their matching source."""

import argparse
import concurrent.futures
import filecmp
import hashlib
import os
import shutil
import subprocess
import tarfile
import tempfile
import zipfile
from pathlib import Path
import icu_data

MSYS_SOURCES = "https://repo.msys2.org/mingw/sources/"
SYSTEM_TOOLS = Path(os.environ["SystemRoot"]) / "System32"
INNO_SOURCE = "https://github.com/jrsoftware/issrc/archive/refs/tags/is-6_7_4.zip"
REVIEWED_BASES = set("""
brotli bzip2 crt double-conversion freetype gcc gettext glib2 graphite2
harfbuzz headers icu libb2 libffi libiconv libjpeg-turbo libpng libusb
md4c pcre2 qt6-base qt6-svg winpthreads zlib zstd
""".split())


def package_data(path):
    values = {}
    for field in path.read_text(encoding="utf-8").strip().split("\n\n"):
        if not field.strip():
            continue
        key, *entries = field.splitlines()
        values[key] = entries
    return values


def download(url, target):
    subprocess.run([str(SYSTEM_TOOLS / "curl.exe"), "--fail", "--silent", "--show-error", "--location",
                    "--retry", "2", "--retry-all-errors", "--connect-timeout", "15", "--max-time", "120",
                    "--output", str(target), url], check=True)


def reuse_sources(bundle, folder, wanted):
    """Only reuse downloads from the verified source ZIP built earlier in this job."""
    expected = os.environ.get("CBA03_REUSE_SOURCES_SHA256", "").lower()
    if not bundle or not expected:
        return
    try:
        with bundle.open("rb") as raw:
            if hashlib.file_digest(raw, "sha256").hexdigest() != expected:
                print("Source ZIP digest mismatch, downloading fresh sources.")
                return
            raw.seek(0)
            with zipfile.ZipFile(raw) as previous, tempfile.TemporaryDirectory(dir=folder) as stage:
                names = wanted.intersection(previous.namelist())
                for name in names:
                    with previous.open(name) as entry, (Path(stage) / name).open("wb") as output:
                        shutil.copyfileobj(entry, output)
                for name in names:
                    (Path(stage) / name).rename(folder / name)
                print(f"Reused {len(names)} matching source archives.")
    except (OSError, zipfile.BadZipFile) as error:
        print(f"Cannot reuse source ZIP, downloading missing sources: {error}")


def download_source(folder, name):
    archive = folder / name
    if not archive.exists():
        download(MSYS_SOURCES + name, archive)
    try:
        with tarfile.open(archive, 'r:zst') as source:
            contents = source.getnames()
    except (tarfile.TarError, OSError) as error:
        raise RuntimeError(f"Cannot read the MSYS2 source archive {name}: {error}") from error
    if not any(Path(entry).name == "PKGBUILD" for entry in contents):
        raise RuntimeError(f"Missing MSYS2 build recipe in {name}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prefix", type=Path, required=True)
    parser.add_argument("--dist", type=Path, required=True)
    adapter = parser.add_mutually_exclusive_group(required=True)
    adapter.add_argument("--gsusb", type=Path)
    adapter.add_argument("--factory-sdk", type=Path)
    parser.add_argument("--sources", type=Path, required=True)
    parser.add_argument("--reuse-sources", type=Path,
                        help="Previous source ZIP pinned by CBA03_REUSE_SOURCES_SHA256")
    args = parser.parse_args()
    prefix = args.prefix.resolve()
    root = prefix.parent
    dist = args.dist.resolve()
    sources = args.sources.resolve()
    # The CPython distribution and PyPI wheels carry their own license files in runtime/.
    runtime = {path.relative_to(dist).as_posix(): path for path in dist.rglob("*.dll")
               if path.relative_to(dist).parts[0] != "runtime"}
    if "libusb-1.0.dll" not in runtime:
        raise RuntimeError("Studio requires dynamically linked libusb")
    if args.factory_sdk:
        for name, source in (("libdm_device.dll", "C&C++/lib/v1.1.0/windows/mingw/libdm_device.dll"),
                             ("libusb-1.0.dll", "Python/demo/libusb-1.0.dll")):
            if not filecmp.cmp(runtime.pop(name), args.factory_sdk / source, shallow=False):
                raise RuntimeError(f"{name} differs from the pinned vendor SDK")
    wanted = {path.name.lower() for path in runtime.values()}
    packages = {}
    owners = {}
    for files_path in sorted((root / "var/lib/pacman/local").glob("*/files")):
        is_prefix = files_path.parent.name.startswith(
            "mingw-w64-" + ("ucrt-" if prefix.name == "ucrt64" else "") + "x86_64-"
        )
        if not is_prefix:
            continue
        files = package_data(files_path).get("%FILES%", [])
        info = package_data(files_path.with_name("desc"))
        name, = info["%NAME%"]
        packages[name] = (info, files)
        for file in files:
            if Path(file).name.lower() in wanted and file.startswith(prefix.name + "/"):
                owners.setdefault(Path(file).name.lower(), []).append((name, root / file))

    shipped = {}
    optimized_icu = []
    for relative, path in sorted(runtime.items()):
        matches = set()
        for name, original in owners.get(path.name.lower(), []):
            if not original.is_file():
                continue
            if filecmp.cmp(path, original, shallow=False):
                matches.add(name)
            elif (packages[name][0]["%BASE%"] == ["mingw-w64-icu"] and path.name.startswith("libicudt")
                  and icu_data.READ_ONLY.get(icu_data.digest(original)) == icu_data.digest(path)):
                matches.add(name)
                optimized_icu.append(relative)
        if len(matches) != 1:
            raise RuntimeError(f"Cannot establish exact MSYS2 package ownership of {relative}")
        shipped.setdefault(matches.pop(), []).append(relative)

    # The standalone updater helper links statically so it can run from a temp
    # directory. Include its GCC and MinGW-w64 runtime sources and notices too.
    package_prefix = "mingw-w64-" + ("ucrt-" if prefix.name == "ucrt64" else "") + "x86_64-"
    static_runtime = "CBA03Apply.exe (toolchain runtime/headers)"
    for name in ["crt", "headers", "winpthreads"]:
        shipped.setdefault(package_prefix + name, []).append(static_runtime)
    gcc_runtime = [name for name in shipped if packages[name][0]["%BASE%"] == ["mingw-w64-gcc"]]
    if not gcc_runtime:
        raise RuntimeError("Cannot identify the GCC runtime packages accompanying CBA03Apply.exe")
    for name in gcc_runtime:
        shipped[name].append(static_runtime)

    licenses = dist / "licenses"
    licenses.mkdir(exist_ok=True)
    repo = Path(__file__).resolve().parent.parent
    shutil.copyfile(repo / "LICENSE", dist / "LICENSE")
    shutil.copyfile(repo / "packaging/RUNTIME-LICENSES.md", licenses / "RUNTIME-LICENSES.md")
    notes = ["# Third-party components", "", "See licenses/RUNTIME-LICENSES.md for source and relinking instructions.", ""]
    for library in optimized_icu:
        notes.extend([f"{library} uses a read-only ICU data section. See licenses/icu_data.py for the exact build step.", ""])
    if optimized_icu:
        shutil.copyfile(repo / "packaging/icu_data.py", licenses / "icu_data.py")
    archives = set()
    package_lock = []
    for name, binaries in sorted(shipped.items()):
        info, files = packages[name]
        base, = info["%BASE%"]
        version, = info["%VERSION%"]
        if base.removeprefix("mingw-w64-") not in REVIEWED_BASES:
            raise RuntimeError(f"Review redistribution terms for new dependency {base} before publishing")
        license_files = [file for file in files if '/share/licenses/' in file and not file.endswith('/')]
        if base == "mingw-w64-icu":
            license_files.extend(file for file in files if "/share/icu/" in file and file.endswith("/LICENSE"))
        if not license_files or not info.get("%LICENSE%"):
            raise RuntimeError(f"Missing license information for {name}")
        for file in license_files:
            target = licenses / name / Path(file).relative_to(prefix.name)
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(root / file, target)

        archive_name = f"{base}-{version.split(':')[-1]}.src.tar.zst"
        archives.add(archive_name)
        package_lock.append(f"{name} {version}")
        notes.extend([
            f"## {name} {version}",
            "",
            f"- Package licenses: {'; '.join(info['%LICENSE%'])}",
            f"- Files: {', '.join(binaries)}",
            f"- MSYS2 source: {MSYS_SOURCES + archive_name}",
            "",
        ])

    pin = subprocess.check_output(["git", "-C", str(args.gsusb or args.factory_sdk), "rev-parse", "HEAD"], text=True).strip()
    if args.gsusb:
        notes.extend(["## gsusb-canfd (MIT)", "", f"- Linked into CBA03Link.exe at commit {pin}.",
                      "- License: licenses/gsusb-canfd.txt", ""])
    else:
        notes.extend(["## Damiao DM_DeviceSDK 1.1.0", "", "- Vendor runtime: libdm_device.dll.",
                      f"- SDK: https://gitee.com/kit-miao/dm-device-sdk/tree/{pin}",
                      "- The SDK also supplies libusb-1.0.dll (libusb 1.0.29); see licenses/libusb.txt.", ""])
    notes.extend([
        "## Pillow 13.0.0 with upstream ImageMath security fix (MIT-CMU)", "",
        "- Extension: runtime/Lib/site-packages/PIL/_imagingmath.cp312-win_amd64.pyd",
        "- Source and license: runtime/pillow-imagemath-source.zip",
        "- Fix: https://github.com/python-pillow/Pillow/commit/f1d7ae17507a9131ee5f7599dd045a6ef4d40e08", "",
        "## Inno Setup 6.7.4 (installer and uninstaller stubs)", "",
        f"- Source: {INNO_SOURCE}", "- License: licenses/inno-setup.txt", "",
    ])
    (dist / "THIRD_PARTY_LICENSES.md").write_text("\n".join(notes), encoding="utf-8")
    (licenses / "MSYS2-packages.txt").write_text("\n".join(package_lock) + "\n", encoding="utf-8")
    sources.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as temporary:
        folder = Path(temporary)
        inno_source = folder / "inno-setup-6.7.4.zip"
        reuse_sources(args.reuse_sources, folder, archives | {inno_source.name})
        with concurrent.futures.ThreadPoolExecutor(max_workers=4) as executor:
            list(executor.map(lambda name: download_source(folder, name), sorted(archives)))
        if not inno_source.exists():
            download(INNO_SOURCE, inno_source)
        with zipfile.ZipFile(inno_source) as inno:
            license_name = next(name for name in inno.namelist() if name.lower().endswith("/license.txt"))
            (licenses / "inno-setup.txt").write_bytes(inno.read(license_name))
        if args.gsusb:
            subprocess.run(["git", "-C", str(args.gsusb), "archive", "--format=zip",
                            "--prefix=gsusb-canfd/", "--output", str(folder / f"gsusb-canfd-{pin}.zip"), pin], check=True)
        else:
            libusb = folder / "libusb-1.0.29.zip"
            download("https://github.com/libusb/libusb/archive/refs/tags/v1.0.29.zip", libusb)
            with zipfile.ZipFile(libusb) as archive:
                (licenses / "libusb.txt").write_bytes(archive.read("libusb-1.0.29/COPYING"))
        with zipfile.ZipFile(sources, "w") as bundle:
            for path in sorted(folder.iterdir()):
                bundle.write(path, path.name)
            bundle.write(dist / "THIRD_PARTY_LICENSES.md", "THIRD_PARTY_LICENSES.md")
            bundle.write(licenses / "RUNTIME-LICENSES.md", "RUNTIME-LICENSES.md")
            bundle.write(licenses / "MSYS2-packages.txt", "MSYS2-packages.txt")
            bundle.write(dist / "runtime/pillow-imagemath-source.zip", "pillow-imagemath-source.zip")
            if optimized_icu:
                bundle.write(licenses / "icu_data.py", "icu_data.py")


if __name__ == "__main__":
    main()
