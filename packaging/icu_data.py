"""Make reviewed MSYS2 ICU constant data read-only in the deployed copy only."""
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile


# The sole export is icudtXX_dat, declared const by ICU. These two packages mark the
# entire .rodata section writable. Only the write flag and PE checksum may differ.
# Keys are original SHA-256 digests, values are the verified objcopy results.
READ_ONLY = {
    # mingw-w64-x86_64-icu 78.3-1
    "3bc1b9af8b4346dfa579478c3ee9f227444a9b07a94b3f77a56e67509ab66112":
        "7435f8d23675792832f95d4083e478181aa9d0711edcf424451e66b84220e531",
    # mingw-w64-ucrt-x86_64-icu 79.1-1
    "e3dc22cd536a346e6c03397cfb9c4395aa333763a5fd8c064f18403239ff3815":
        "bed6a9eb91350bbc13d5725faa51add7890770fdc9b50f78e342355645cb5779",
}


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def deploy(toolchain, dist, name):
    original = toolchain / name
    expected = READ_ONLY.get(digest(original))
    if not expected:
        print(f"Keeping the upstream {name} unchanged (unreviewed package).")
        return
    with tempfile.TemporaryDirectory(dir=dist) as work:
        output = Path(work) / name
        subprocess.run([toolchain / "objcopy.exe", "--preserve-dates", "--set-section-flags",
                        ".rodata=alloc,load,readonly,data,contents", original, output], check=True)
        if digest(output) != expected:
            raise RuntimeError(f"Unexpected objcopy output for {name}")
        output.replace(dist / name)
        print(f"Deployed verified read-only ICU data in {name}.")


if __name__ == "__main__":
    deploy(Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3])
