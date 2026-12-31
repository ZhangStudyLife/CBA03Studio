"""Rebuild legacy.sha256 from the original public Windows installers.

This maintenance command is not part of a build. In PowerShell, with innounp 2.71.4:

    '1.0.0','1.0.1','1.1.0','1.1.1','1.1.2' | ForEach-Object {
        gh release download "v$_" -p "CBA03Studio-v$_-windows-x64.exe" -D build/legacy
    }
    py -3.12 packaging/legacy_inventory.py build/legacy --innounp path/to/innounp.exe

The SHA-256 values below come from the GitHub release asset digests.
Installers are verified and unpacked, never executed.
"""
import argparse
import hashlib
from pathlib import Path
import subprocess
import tempfile

INSTALLERS = {
    "1.0.0": "329a4fad464fd8ef13690a21eb825eb2571b1d62c40c2c89680326564737a049",
    "1.0.1": "c7dab9856cb301e40c0ada6f9d31c63415c6b1cb947b8a7f25c440a9b26231d6",
    "1.1.0": "3e9ab563fff5df3304b31691c298a834cf0923fd5983e0e9fdc28f81121915f9",
    "1.1.1": "3344d3cab7e3d7cf0426acd3c06c556439e871a4ff799a2f2ef5db7540884d45",
    "1.1.2": "ef9d1555ae437a853af0469d34f4dab103aeb8f2f6801a87b5fe24606a7e5fc6",
}
RETIRED_DLLS = {
    "libicudt78.dll", "libicuin78.dll", "libicuuc78.dll",
    "Qt6Svg.dll", "libffi-8.dll", "libgio-2.0-0.dll", "libgmodule-2.0-0.dll", "libgobject-2.0-0.dll",
    "libjpeg-8.dll", "generic/qtuiotouchplugin.dll", "iconengines/qsvgicon.dll", "imageformats/qgif.dll",
    "imageformats/qjpeg.dll", "imageformats/qsvg.dll", "networkinformation/qglib.dll",
    "styles/qmodernwindowsstyle.dll", "tls/qcertonlybackend.dll",
}


def retired(path):
    if path.as_posix() in RETIRED_DLLS or path.as_posix() == "runtime/DLLs/_ctypes_test.pyd":
        return True
    if path.is_relative_to("runtime/tcl"):
        return path.suffix == ".lib"
    if path.is_relative_to("runtime/Lib/site-packages/robotmc-0.2.2.dist-info"):
        return True
    if path.is_relative_to("runtime/Lib/site-packages"):
        return ("tests" in path.parts or path.match("bin/*.exe") or
                ("fontTools" in path.parts and path.suffix == ".c"))
    return False


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--innounp", default="innounp.exe")
    args = parser.parse_args()
    entries = set()
    for version, expected in INSTALLERS.items():
        setup = args.folder / f"CBA03Studio-v{version}-windows-x64.exe"
        if sha256(setup) != expected:
            raise RuntimeError(f"Unexpected installer digest for {setup}")
        with tempfile.TemporaryDirectory() as temp:
            subprocess.run([args.innounp, "-x", f"-d{temp}", "-y", "-q", setup],
                           check=True, stdout=subprocess.DEVNULL)
            root = Path(temp) / "{app}"
            if version.startswith("1.0."):
                print(f"Original {version} executable for studio.iss: {sha256(root / 'CBA03Studio.exe')}")
            elif (root / "runtime/studio-runtime.txt").read_text() != "07a5c222e4667398":
                raise RuntimeError(f"Unexpected runtime in {setup}")
            for file in root.rglob("*"):
                relative = file.relative_to(root)
                if file.is_file() and retired(relative):
                    entries.add((str(relative), sha256(file)))
    manifest = Path(__file__).with_name("legacy.sha256")
    manifest.write_text("".join(f"{digest}  {path}\n" for path, digest in sorted(entries)), encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
