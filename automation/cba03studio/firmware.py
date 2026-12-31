"""Check and build CyberBeast's CBA03 application without opening a CAN adapter."""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
from urllib.error import HTTPError
from urllib.request import Request, urlopen
from zipfile import BadZipFile, ZipFile

REPOSITORY = "cyberbeast0829/robot_mc"
BRANCH = "CBA03_v4.2.89"
HARDWARE = "4.2.89"
APP_BASE, APP_END = 0x08008000, 0x0807C000

# Reviewed against c29399ed. A change to either file needs a new comparison with upstream make.
BUILD_FILES = {
    "Makefile": "1f6975b1cfc5e39124ff170a23282cafcf9b62a9b5f576835ce6c91fefc2169c",
    "N32H473CE_FLASH.ld": "12a933bb7b9ab8b6c115f23aad9dbde2022e5fe96632a3691f35050d8fa09062",
}


def _fetch(url, limit=128 * 1024):
    try:
        with urlopen(Request(url, headers={"User-Agent": "CBA03Studio"}), timeout=20) as response:
            if response.status != 200 or not response.url.startswith("https://"):
                raise ValueError("GitHub 响应无效")
            data = response.read(limit + 1)
    except HTTPError as error:
        if error.code in (403, 429):
            raise ValueError("GitHub 限制了请求，请稍后重试") from error
        raise
    if len(data) > limit:
        raise ValueError("GitHub 响应过大")
    return data


def _info(commit, main, hardware):
    def number(header, name):
        matches = re.findall(rb"(?m)^[ \t]*#define[ \t]+" + name.encode() + rb"[ \t]+(\d{1,3})[ \t]*\r?$", header)
        if len(matches) != 1 or int(matches[0]) > 255:
            raise ValueError("无法确认固件版本字段 " + name)
        return int(matches[0])

    hw = ".".join(str(number(hardware, "HW_VERSION_" + part)) for part in ("MAJOR", "MINOR", "VARIANT"))
    fw = ".".join(str(number(main, "FW_VERSION_" + part)) for part in ("MAJOR", "MINOR", "REVISION"))
    if hw != HARDWARE:
        raise ValueError(f"上游硬件版本 {hw} 与 CBA03 {HARDWARE} 不符")
    return dict(commit=commit, hardware=hw, version=fw,
                unreleased=bool(number(main, "FW_VERSION_UNRELEASED")),
                url=f"https://github.com/{REPOSITORY}/commit/{commit}")


def check():
    branch = json.loads(_fetch(f"https://api.github.com/repos/{REPOSITORY}/branches/{BRANCH}"))
    if not isinstance(branch, dict) or branch.get("name") != BRANCH or not isinstance(branch.get("commit"), dict):
        raise ValueError("未找到官方 CBA03 硬件分支")
    commit = branch["commit"].get("sha")
    if not isinstance(commit, str) or not re.fullmatch("[0-9a-f]{40}", commit):
        raise ValueError("无效的官方提交号")
    base = f"https://raw.githubusercontent.com/{REPOSITORY}/{commit}/Core/Inc/"
    return _info(commit, _fetch(base + "main.h"), _fetch(base + "hw_config.h"))


def _unpack(archive, root, info):
    prefix = f"robot_mc-{info['commit']}/"
    with ZipFile(archive) as source:
        if source.comment != info["commit"].encode() or len(source.filelist) > 4096:
            raise ValueError("源码包与所选提交不一致")
        for name, expected in BUILD_FILES.items():
            entry = source.getinfo(prefix + name)
            if entry.file_size > 128 * 1024 or hashlib.sha256(source.read(entry)).hexdigest() != expected:
                raise ValueError(f"上游 {name} 已更改，请先复核构建配置与应用区布局")
        # Do not extract or run upstream scripts or executables.
        remaining = 32 * 1024 * 1024
        for entry in source.infolist():
            name = entry.filename.removeprefix(prefix)
            if name not in BUILD_FILES and not re.fullmatch(
                    r"(?:Core|Drivers|third_party/CANopenNode)/[a-zA-Z0-9_./-]+\.[chS]", name):
                continue
            path = Path(name)
            remaining -= entry.file_size
            if (not entry.filename.startswith(prefix) or ".." in path.parts or path.is_reserved() or remaining < 0
                    or entry.file_size > 8 * 1024 * 1024):
                raise ValueError("源码包路径或大小无效")
            target = root / path
            target.parent.mkdir(parents=True, exist_ok=True)
            with source.open(entry) as src, target.open("xb") as dest:
                shutil.copyfileobj(src, dest)
    inc = root / "Core/Inc"
    if _info(info["commit"], (inc / "main.h").read_bytes(), (inc / "hw_config.h").read_bytes()) != info:
        raise ValueError("源码包版本与检查结果不一致")


def _compile(root, gcc, objcopy):
    def run(program, *args):
        with tempfile.TemporaryFile() as errors:
            result = subprocess.run([program, *args], cwd=root, stdout=subprocess.DEVNULL, stderr=errors, timeout=180,
                                    creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0)
            if result.returncode:
                errors.seek(max(0, errors.tell() - 1500))
                raise ValueError("固件编译失败\n" + errors.read().decode(errors="replace"))

    def files(pattern):
        return sorted(p.relative_to(root).as_posix() for p in root.glob(pattern))

    # Preserve the manufacturer's object order. Pass literal compiler options, never a shell or make command.
    makefile = (root / "Makefile").read_text(encoding="utf-8")
    canopen = re.findall(r"(?m)^third_party/CANopenNode/[\w/]+\.c", makefile)
    sources = (files("Core/Src/*.c") + canopen + ["Drivers/CMSIS/core/arm_common_tables.c"]
               + files("Drivers/n32h47x_48x_std_periph_driver/src/*.c")
               + files("Drivers/n32h47x_48x_usbfsd_driver/src/*.c"))
    startup = "Drivers/CMSIS/device/startup/startup_n32h47x_48x_gcc.S"
    objects = [Path(path).stem + ".o" for path in [*sources, startup]]
    if len(set(map(str.lower, objects))) != len(objects):
        raise ValueError("上游源文件出现重名，需复核构建配置")
    mcu = ("-mcpu=cortex-m4", "-mthumb", "-mfpu=fpv4-sp-d16", "-mfloat-abi=hard")
    flags = (*mcu, "-O2", "-Wall", "-fdata-sections", "-ffunction-sections")
    run(gcc, "-c", *flags, "-DN32H473", "-DARM_MATH_CM4", "-DHSE_VALUE=24000000", "-D__FPU_PRESENT=1",
        "-ICore/Inc", "-Ithird_party/CANopenNode", "-IDrivers/CMSIS/core", "-IDrivers/CMSIS/device",
        "-IDrivers/n32h47x_48x_std_periph_driver/inc", "-IDrivers/n32h47x_48x_usbfsd_driver/inc",
        "-std=gnu11", "-fno-strict-aliasing", *sources)
    run(gcc, "-x", "assembler-with-cpp", "-c", *flags, startup)
    run(gcc, *objects, *mcu, "-specs=nano.specs", "-u", "_printf_float", "-TN32H473CE_FLASH.ld",
        "-lc", "-lm", "-lnosys", "-Wl,--gc-sections", "-o", "robot_mc.elf")
    run(objcopy, "-O", "binary", "-S", "robot_mc.elf", "robot_mc.bin")
    return (root / "robot_mc.bin").read_bytes()


def build(info, archive=None):
    if info["unreleased"]:
        raise ValueError("官方源码标记为开发版，暂不提供一键构建")
    gcc = shutil.which("arm-none-eabi-gcc")
    objcopy = shutil.which("arm-none-eabi-objcopy", path=str(Path(gcc).parent)) if gcc else None
    if not objcopy:
        raise ValueError("请先将 Arm GNU Toolchain 的 arm-none-eabi-gcc 和 objcopy 加入 PATH")
    with tempfile.TemporaryDirectory(prefix="cba03-") as temporary:
        root = Path(temporary)
        if archive is None:
            archive = root / "source.zip"
            archive.write_bytes(_fetch(f"https://codeload.github.com/{REPOSITORY}/zip/{info['commit']}", 16 * 1024 * 1024))
        try:
            _unpack(archive, root, info)
        except (KeyError, BadZipFile) as exc:
            raise ValueError("官方源码包损坏或缺少构建文件") from exc
        image = _compile(root, gcc, objcopy)
    if not 10 <= len(image) <= APP_END - APP_BASE:
        raise ValueError("构建结果超出应用区")
    sp, pc = struct.unpack_from("<II", image)
    if not (0x20000000 < sp <= 0x20024000 and not sp & 3 and pc & 1 and APP_BASE + 8 <= pc < APP_BASE + len(image)):
        raise ValueError("构建结果的向量表无效")
    if struct.unpack_from("<H", image, pc - 1 - APP_BASE)[0] == 0xffff:
        raise ValueError("构建结果的复位入口为空")
    return image


def run(commit=None, output=None):
    if (commit is None) != (output is None):
        raise ValueError("构建需同时指定 --build 完整提交号和 --output 新的 BIN 文件路径")
    if output and (output.suffix.lower() != ".bin" or output.exists()):
        raise ValueError("请指定尚不存在的 .bin 文件")
    info = check()
    if commit is not None:
        if commit != info["commit"]:
            raise ValueError("官方分支已更新或提交号不匹配，请重新检查")
        image = build(info)
        # Publish only a complete application. On Windows rename refuses an existing destination.
        with tempfile.TemporaryDirectory(dir=output.parent) as stage:
            partial = Path(stage) / "application.part"
            partial.write_bytes(image)
            if output.exists():
                raise FileExistsError("目标文件已存在，请选择新文件")
            partial.rename(output)
        info.update(path=str(output.resolve()), size=len(image), sha256=hashlib.sha256(image).hexdigest())
    return info
