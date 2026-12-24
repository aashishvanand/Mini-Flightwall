#!/usr/bin/env python3
"""Puts the built admin console into merged first-flash images, so a board
flashed over USB has its web page without running deploy_web.py.

Builds a FATFS image of the console (gzipped, under /web, as the firmware
serves it) with ESP-IDF's own generator, writes it into the `ffat` partition of
each image, then extracts it again with ESP-IDF's parser and compares every file.

Usage (the Release workflow does this):
    pip install construct
    python3 tools/add_web_console.py --idf <esp-idf checkout> build/64x64/*.merged.bin

Needs only components/fatfs of the ESP-IDF checkout, and web/dist already built.
"""

import argparse
import gzip
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

DIST_DIR = Path(__file__).resolve().parent.parent / "matrix64" / "03_aircraft_display" / "web" / "dist"
PARTITION_TABLE = 0x8000
SECTOR = 4096  # CONFIG_FATFS_SECTOR_4096 / CONFIG_WL_SECTOR_SIZE in the Arduino core


def find_fat_partition(image):
    """(offset, size) of the data/fat entry in the image's partition table."""
    for at in range(PARTITION_TABLE, PARTITION_TABLE + 0xC00, 32):
        magic, kind, subtype, offset, size = struct.unpack_from("<HBBII", image, at)
        if magic != 0x50AA:
            break
        if (kind, subtype) == (0x01, 0x81):
            return offset, size
    raise ValueError("no FAT partition in the partition table")


def build_fat(dist, idf, size, work):
    """The partition's content, after checking that it reads back unchanged."""
    fatfs = Path(idf).resolve() / "components" / "fatfs"
    root, out, back = work / "root", work / "ffat.bin", work / "back"
    back.mkdir()
    expected = {}
    for path in sorted(p for p in dist.rglob("*") if p.is_file()):
        rel = f"web/{path.relative_to(dist).as_posix()}.gz"
        expected[rel] = gzip.compress(path.read_bytes(), mtime=0)
        (root / rel).parent.mkdir(parents=True, exist_ok=True)
        (root / rel).write_bytes(expected[rel])
    if "web/index.html.gz" not in expected:
        raise ValueError(f"{dist}/index.html missing -- build the console first")

    subprocess.run([sys.executable, fatfs / "wl_fatfsgen.py", root, "--output_file", out,
                    "--partition_size", str(size), "--sector_size", str(SECTOR),
                    "--long_name_support", "--use_default_datetime"], check=True)
    fat = out.read_bytes()
    if len(fat) != size:
        raise ValueError(f"FAT image is {len(fat)} bytes, the partition {size}")

    # The parser extracts into a folder below its working directory.
    subprocess.run([sys.executable, fatfs / "fatfsparse.py", "--wl-layer", "enabled", out],
                   cwd=back, check=True, stdout=subprocess.DEVNULL)
    top = next(p for p in back.iterdir() if p.is_dir())
    found = {p.relative_to(top).as_posix(): p.read_bytes() for p in top.rglob("*") if p.is_file()}
    if {k.lower(): v for k, v in found.items()} != {k.lower(): v for k, v in expected.items()}:
        raise ValueError(f"FAT image doesn't read back as written: {sorted(found)}")
    return fat, len(expected)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("images", nargs="+", type=Path, help="merged .bin files, changed in place")
    parser.add_argument("--idf", required=True, type=Path, help="ESP-IDF checkout (components/fatfs is enough)")
    parser.add_argument("--dist", type=Path, default=DIST_DIR, help="built console (default: web/dist)")
    args = parser.parse_args()

    built = {}  # partition size -> content
    try:
        for path in args.images:
            image = bytearray(path.read_bytes())
            offset, size = find_fat_partition(image)
            if offset + size > len(image):
                raise ValueError(f"{path} ends before its FAT partition does; is it a merged image?")
            if image[offset:offset + size].strip(b"\xff"):
                raise ValueError(f"{path}: the FAT partition isn't empty")
            if size not in built:
                with tempfile.TemporaryDirectory() as tmp:
                    built[size] = build_fat(args.dist, args.idf, size, Path(tmp))
            fat, count = built[size]
            image[offset:offset + size] = fat
            path.write_bytes(image)
            print(f"{path}: {count} console files at 0x{offset:x}")
    except (OSError, ValueError, subprocess.CalledProcessError) as e:
        sys.exit(f"error: {e}")


if __name__ == "__main__":
    main()
