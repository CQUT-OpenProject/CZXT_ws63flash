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

if os.name == "posix":
    import pty
    import select
    import time

    master, slave = pty.openpty()
    hello = bytes.fromhex("efbeadde1200f00f00c2010008010000e064")
    ack = bytes.fromhex("efbeadde0c00e11e5a00")
    for reply in (True, False):
        with subprocess.Popen([tool, "probe", os.ttyname(slave), "--json",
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
