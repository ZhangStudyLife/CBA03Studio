"""Offline source-check regressions and optional equivalence test against a pinned upstream build."""
from io import BytesIO
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "automation/cba03studio"))
import firmware

COMMIT = "c29399ed598f2898c488222900a1a191c3523f20"
HW = b"#define HW_VERSION_MAJOR 4\n#define HW_VERSION_MINOR 2\n#define HW_VERSION_VARIANT 89\n"
FW = (b"#define FW_VERSION_MAJOR 1\n#define FW_VERSION_MINOR 1\n#define FW_VERSION_REVISION 6\n"
      b"#define FW_VERSION_UNRELEASED 0\n")
BRANCH = json.dumps(dict(name=firmware.BRANCH, commit=dict(sha=COMMIT))).encode()


class FirmwareTest(unittest.TestCase):
    def test_check_reads_the_same_commit(self):
        with patch.object(firmware, "_fetch", side_effect=[BRANCH, FW, HW]) as get:
            info = firmware.run()
        self.assertEqual(info["hardware"], "4.2.89")
        self.assertEqual(info["version"], "1.1.6")
        self.assertFalse(info["unreleased"])
        self.assertTrue(get.call_args_list[0].args[0].endswith("/branches/CBA03_v4.2.89"))
        for call in get.call_args_list[1:]:
            self.assertIn("/" + COMMIT + "/Core/Inc/", call.args[0])

    def test_wrong_board_unreleased_or_malformed_metadata(self):
        for branch, main, hardware in (
                (BRANCH.replace(b"CBA03", b"CBA04"), FW, HW),
                (BRANCH.replace(COMMIT.encode(), b"main"), FW, HW),
                (BRANCH, FW, HW.replace(b"89", b"98")),
                (BRANCH, FW + FW, HW), (BRANCH, b"<html>", HW)):
            with patch.object(firmware, "_fetch", side_effect=[branch, main, hardware]), self.assertRaises(ValueError):
                firmware.run()
        with self.assertRaisesRegex(ValueError, "开发版"):
            firmware.build(firmware._info(COMMIT, FW.replace(b"UNRELEASED 0", b"UNRELEASED 1"), HW), None)

    def test_recheck_and_save_new_files_only(self):
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp) / "固件.bin"
            with patch.object(firmware, "_fetch", side_effect=[BRANCH, FW, HW]), self.assertRaises(ValueError):
                firmware.run("a" * 40, out)
            self.assertFalse(out.exists())
            out.write_bytes(b"existing")
            with self.assertRaises(ValueError):
                firmware.run(COMMIT, out)
            self.assertEqual(out.read_bytes(), b"existing")

    def test_reject_changed_recipe_or_archive(self):
        for sha in [COMMIT, "a" * 40]:
            buf = BytesIO()
            with zipfile.ZipFile(buf, "w") as archive:
                archive.comment = sha.encode()
                archive.writestr(f"robot_mc-{COMMIT}/Makefile", "modified")
            with tempfile.TemporaryDirectory() as temp, self.assertRaises(ValueError):
                firmware._unpack(buf, Path(temp), firmware._info(COMMIT, FW, HW))

    def test_concurrent_output_is_preserved(self):
        with tempfile.TemporaryDirectory() as temp:
            target = Path(temp) / "固件.bin"
            def compile_while_saving(info):
                target.write_bytes(b"existing")
                return b"new build"
            with patch.object(firmware, "check", return_value={"commit": COMMIT}), \
                    patch.object(firmware, "build", side_effect=compile_while_saving), self.assertRaises(FileExistsError):
                firmware.run(COMMIT, target)
            self.assertEqual(target.read_bytes(), b"existing")
            self.assertEqual(list(Path(temp).iterdir()), [target])


def compare(archive, reference):
    with zipfile.ZipFile(archive) as package:
        inc = f"robot_mc-{COMMIT}/Core/Inc/"
        info = firmware._info(COMMIT, package.read(inc + "main.h"), package.read(inc + "hw_config.h"))
    image = firmware.build(info, archive)
    if image != reference.read_bytes():
        raise RuntimeError("Studio firmware build differs from robot_mc make all")
    print(f"Matched upstream {COMMIT}: {len(image)} bytes")


if __name__ == "__main__":
    if len(sys.argv) == 3:
        compare(Path(sys.argv[1]), Path(sys.argv[2]))
    else:
        unittest.main()
