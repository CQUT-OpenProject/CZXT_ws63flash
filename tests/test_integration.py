"""Exercise the installed CLI with synthetic packages and a virtual ROM."""
import binascii
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

tool = sys.argv[1]


def run(*args, ok=True):
    result = subprocess.run([tool, *args], capture_output=True, timeout=5)
    assert result.returncode == (0 if ok else 1), (args, result.stderr)
    return result.stdout


def package(name, erase):
    def entry(label, offset, size, kind):
        return struct.pack("<32s5I", label, offset, 1, 0, size, kind)

    table = (struct.pack("<HI", 2, 118) + entry(b"loader", 116, 1, 0)
             + entry(name, 117, erase, 1))
    return struct.pack("<IH", 0xefbeaddf, binascii.crc_hqx(table, 0)) + table + b"ab"


with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "test.fwpkg"
    path.write_bytes(package(b"image", 0xffffffff))
    assert json.loads(run("info", path, "--json"))["images"][1]["chip_erase"]
    args = ["flash", "--dry-run", path, "--json"]
    assert not json.loads(run(*args, ok=False))["success"]
    assert json.loads(run(*args, "--allow-chip-erase"))["chip_erase_planned"]
    run(*args, "--allow-chip-erase", "--protect", "4000:1", ok=False)
    path.write_bytes(package(b"image", 0))
    run(*args, "--protect", "0:1", ok=False)
    run(*args, "--protect", "1:1")
    path.write_bytes(package(b"../escape", 1))
    run("extract", path, "--out", path.parent / "out", ok=False)
    assert not (path.parent / "escape").exists()
    layout = path.parent / "layout.conf"
    layout.write_bytes(b"size=400000\x00protect=0:1000")
    run(*args, "--layout", layout, ok=False)
    path.write_bytes(package(b"loader", 1))
    run("info", path, ok=False)

    # An unknown image type must not be silently skipped during flashing.
    path.write_bytes(package(b"unknown", 0))
    raw = bytearray(path.read_bytes())
    raw[12 + 52 + 48:12 + 52 + 52] = struct.pack("<I", 2)
    raw[4:6] = struct.pack("<H", binascii.crc_hqx(raw[6:116], 0))
    path.write_bytes(raw)
    result = subprocess.run([tool, "flash", "--dry-run", path, "--allow-chip-erase"],
                            capture_output=True, timeout=5)
    assert result.returncode == 1
    assert b"unsupported fwpkg image type" in result.stderr

    # A preflight failure neither replaces the destination nor creates a temp file.
    failing = Path(directory) / "failing.fwpkg"
    failing.write_bytes(b"old-package")
    extra = Path(directory) / "extra.bin"
    extra.write_bytes(b"new-image")
    missing = Path(directory) / "missing.bin"
    # Missing inputs are rejected before the destination is opened.
    result = subprocess.run([tool, "inject", path, f"{extra}@0x300000",
                             f"{missing}@0x300000", "--out", failing],
                            capture_output=True, timeout=5)
    assert failing.read_bytes() == b"old-package"
    assert not list(Path(directory).glob("failing.fwpkg.tmp-*"))

    # A destination with an existing file is replaced only after a full build.
    run("build", extra, "--out", failing)
    assert json.loads(run("info", failing, "--json"))["count"] == 1

    # A failed output operation never leaves a partial package behind.
    destination_dir = Path(directory) / "destination"
    destination_dir.mkdir()
    result = subprocess.run([tool, "build", extra, "--out", destination_dir],
                            capture_output=True, timeout=5)
    assert result.returncode == 1
    assert destination_dir.is_dir()
    assert not list(Path(directory).glob("destination.tmp-*"))

if os.name == "posix":
    import pty
    import select
    import time

    master, slave = pty.openpty()
    # A pseudo-terminal cannot emulate macOS IOSSIOSPEED, so keep this
    # protocol test at the ROM's base rate while real ports use the 1M default.
    hello = bytes.fromhex("efbeadde1200f00f00c2010008010000e064")
    ack = bytes.fromhex("efbeadde0c00e11e5a00")
    for reply in (True, False):
        with subprocess.Popen([tool, "probe", os.ttyname(slave), "--baud", "115200", "--json",
                               "--timeout", "1", "--retries", "1"],
                              stdout=subprocess.PIPE) as proc:
            received = bytearray()
            deadline = time.monotonic() + 5
            while proc.poll() is None:
                if time.monotonic() > deadline:
                    proc.kill()
                    raise TimeoutError("probe did not finish")
                if select.select([master], [], [], 0.05)[0]:
                    received.extend(os.read(master, 4096))
                    if reply and len(received) >= len(hello):
                        os.write(master, ack + struct.pack("<H", binascii.crc_hqx(ack, 0)))
            result = json.load(proc.stdout)
            assert received and received == hello * (len(received) // len(hello))
            assert result["success"] == reply and proc.returncode == int(not reply)
            if not reply:
                assert result["duration_ms"] >= 1900
    os.close(master)
    os.close(slave)
