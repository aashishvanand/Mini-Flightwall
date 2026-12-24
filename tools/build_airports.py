#!/usr/bin/env python3
"""Regenerates n8n/airports.csv (code, city, lat, lon) from the airport-data-js
npm package, for the `airports` data table the workflow's Lookup Airports node
reads. Load it with `python3 tools/import_icons_n8n.py --airports`.

Downloads the pinned package, checks its hash, and only reads the data out of
it: none of the package's code runs. To move to a newer version, change
VERSION and INTEGRITY (`npm view airport-data-js@<version> dist.integrity`).

The data is CC BY 4.0, see "License" in the README. Changes made here: a subset
of airports and columns, coordinates rounded to 2 decimals (about 1 km), city
names shortened and limited to letters the panel's font can show.

Standard library only.
"""

import base64
import csv
import gzip
import hashlib
import io
import json
import re
import sys
import tarfile
import unicodedata
import urllib.request
from pathlib import Path

VERSION = "4.1.2"
INTEGRITY = "sha512-+grjiPNIUSRqGYwbVkcY95vE4r5Zqbzmc9ppSJC/wknCw50HG/lvvheZ8fZsYZEtoiohtZkbA5vzkYsuCOhCFw=="
URL = f"https://registry.npmjs.org/airport-data-js/-/airport-data-js-{VERSION}.tgz"
OUT = Path(__file__).resolve().parent.parent / "n8n" / "airports.csv"

# Letters with no accent to strip.
PLAIN = str.maketrans({"ı": "i", "ł": "l", "Ł": "L", "đ": "d", "Đ": "D", "ħ": "h", "œ": "oe", "Œ": "OE",
                       "ə": "a", "Ə": "A", "’": "'", "‘": "'", "ʻ": "'", "ʼ": "'", "–": "-", "—": "-"})


def panel_text(s):
    """Latin-1 letters stay (the firmware converts them); others lose their accent."""
    out = ""
    for ch in s.translate(PLAIN):
        if ord(ch) > 0xFF:
            ch = "".join(c for c in unicodedata.normalize("NFD", ch) if ord(c) < 0x80)
        out += ch
    return " ".join(out.split())


def city_name(city, airport):
    """"Paris (Orly, Val-de-Marne)" -> "Paris", "Luton, Luton" -> "Luton"."""
    short = re.sub(r"\s*\(.*", "", city).split(",")[0].strip()
    return panel_text(short or airport)


def main():
    with urllib.request.urlopen(URL, timeout=60) as r:
        tgz = r.read()
    got = "sha512-" + base64.b64encode(hashlib.sha512(tgz).digest()).decode()
    if got != INTEGRITY:
        sys.exit(f"{URL}: hash is {got}, expected {INTEGRITY}")
    with tarfile.open(fileobj=io.BytesIO(tgz)) as tar:
        js = tar.extractfile("package/lib/payload.lite.js").read().decode()
    packed = re.search(r'"gzip":"([A-Za-z0-9+/=]+)"', js)
    if not packed:
        sys.exit("payload.lite.js doesn't have the expected format")
    data = json.loads(gzip.decompress(base64.b64decode(packed[1])))

    rows = []
    for code, city, name, lat, lon, kind, scheduled in zip(
            *(data[k] for k in ("iata", "city", "airport", "latitude", "longitude", "type", "scheduled_service")),
            strict=True):
        if not re.fullmatch(r"[A-Z]{3}", code or "") or lat is None or lon is None:
            continue
        # Airports a flight overhead could plausibly use; no airstrips or heliports.
        if scheduled != "TRUE" and kind not in ("large_airport", "medium_airport"):
            continue
        rows.append((code, city_name(city or "", name or ""), f"{lat:.2f}", f"{lon:.2f}"))
    rows.sort()
    with open(OUT, "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(("code", "city", "lat", "lon"))
        w.writerows(rows)
    print(f"{len(rows)} airports written to {OUT}")


if __name__ == "__main__":
    main()
