"""Runs tools/add_web_console.py on a blank 32 MB image with the release's
partition table: python3 tests/tools/test_add_web_console.py <esp-idf checkout>
Needs web/dist built, and `construct` installed."""
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

TOOL = Path(__file__).resolve().parents[2] / "tools" / "add_web_console.py"
FAT_AT, FAT_SIZE = 0x910000, 0x16E0000  # app5M_fat24M_32MB


def run(image):
    return subprocess.run([sys.executable, TOOL, "--idf", sys.argv[1], image], capture_output=True, text=True)


with tempfile.TemporaryDirectory() as tmp:
    image = Path(tmp) / "merged.bin"
    blank = bytearray(b"\xff" * (32 << 20))
    for i, (kind, sub, at, size, name) in enumerate([(1, 2, 0x9000, 0x5000, b"nvs"), (0, 0x10, 0x10000, 0x480000, b"app0"),
                                                     (1, 0x81, FAT_AT, FAT_SIZE, b"ffat")]):
        struct.pack_into("<HBBII16sI", blank, 0x8000 + 32 * i, 0x50AA, kind, sub, at, size, name, 0)
    image.write_bytes(blank)

    r = run(image)
    assert r.returncode == 0, r.stderr
    after = image.read_bytes()
    assert len(after) == len(blank)
    assert after[:FAT_AT] == blank[:FAT_AT] and after[FAT_AT + FAT_SIZE:] == blank[FAT_AT + FAT_SIZE:], "changed outside the FAT partition"
    assert after[FAT_AT:FAT_AT + FAT_SIZE] != blank[FAT_AT:FAT_AT + FAT_SIZE]
    assert run(image).returncode != 0, "a filled partition must not be overwritten"
    image.write_bytes(blank[:FAT_AT + 100])
    assert run(image).returncode != 0, "a short image must be refused"
print("add_web_console: OK")
