#!/usr/bin/env python3
"""Builds the admin console (matrix64/03_aircraft_display/web, a React/MUI
SPA) and deploys it to a board's internal FATFS partition, where the
firmware's handleWebStatic() serves it from.

The deploy is staged (firmware 1.4.0+): files go to /web.next/ on the board,
each upload is checked against the size the board reports writing, and only
then does /api/web/commit swap /web.next/ in for the live /web/. Afterwards
every file is fetched back through the live server and compared byte for
byte. A failed or interrupted deploy leaves the running console untouched.

Every file is gzipped before upload -- the firmware only ever looks up
<path>.gz on FATFS and serves it with Content-Encoding: gzip.

The endpoints need the admin credentials (ADMIN_USER/ADMIN_PASSWORD in
secrets.h). The password is read from $MFW_ADMIN_PASSWORD or prompted for --
never pass it on a command line, where other local users can see it in the
process list.

Usage:
    python3 tools/deploy_web.py <board-ip-or-name.local> [--user admin] [--skip-build]
"""

import argparse
import gzip
import os
import subprocess
import sys
from getpass import getpass
from pathlib import Path

try:
    import requests
except ImportError:
    sys.exit("requests is required: pip install requests")

WEB_DIR = Path(__file__).resolve().parent.parent / "matrix64" / "03_aircraft_display" / "web"
DIST_DIR = WEB_DIR / "dist"


def run_build():
    print(f"Building {WEB_DIR}...")
    # npm ci: exactly the versions in package-lock.json.
    subprocess.run(["npm", "ci"], cwd=WEB_DIR, check=True)
    subprocess.run(["npm", "run", "build"], cwd=WEB_DIR, check=True)


def check(r, what):
    if r.status_code == 401:
        sys.exit(f"{what}: 401 Unauthorized -- check --user / the password against ADMIN_USER/ADMIN_PASSWORD")
    if r.status_code == 404:
        sys.exit(f"{what}: 404 -- the board's firmware predates staged deploys; flash 1.4.0+ first")
    try:
        body = r.json()
    except ValueError:
        body = {}
    if not r.ok or not body.get("ok"):
        sys.exit(f"{what} failed: HTTP {r.status_code} {body.get('error') or r.text[:200]}")
    return body


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("board", help="board's IP or hostname, e.g. 192.168.1.42 or miniflightwall.local")
    parser.add_argument("--user", default="admin", help="admin username (default: admin)")
    parser.add_argument("--password", default=None, help=argparse.SUPPRESS)  # deprecated: visible in `ps`
    parser.add_argument("--skip-build", action="store_true", help="deploy the existing web/dist without rebuilding")
    args = parser.parse_args()

    if args.password:
        print("warning: --password is visible to other local users; use $MFW_ADMIN_PASSWORD or the prompt",
              file=sys.stderr)
    if not args.skip_build:
        run_build()
    if not DIST_DIR.is_dir():
        sys.exit(f"{DIST_DIR} not found -- run without --skip-build, or `npm run build` in {WEB_DIR} first")
    files = sorted(p for p in DIST_DIR.rglob("*") if p.is_file())
    if not files:
        sys.exit(f"no files found under {DIST_DIR}")
    if not (DIST_DIR / "index.html").is_file():
        sys.exit(f"{DIST_DIR}/index.html missing -- refusing to deploy a build without an entry page")

    password = args.password or os.environ.get("MFW_ADMIN_PASSWORD") or getpass(
        f"Admin password for {args.user}@{args.board}: ")
    session = requests.Session()
    session.auth = (args.user, password)
    base = f"http://{args.board}"

    print("Preparing staging area on the board...")
    check(session.post(f"{base}/api/web/clear", timeout=30), "clear staging")

    for path in files:
        rel = path.relative_to(DIST_DIR).as_posix()
        gz_name = f"{rel}.gz"
        gz_body = gzip.compress(path.read_bytes(), mtime=0)
        print(f"  {rel} ({len(gz_body)} bytes gzipped)")
        body = check(session.post(f"{base}/api/web/upload", files={"file": (gz_name, gz_body)}, timeout=60),
                     f"upload {rel}")
        if body.get("bytes") != len(gz_body):
            sys.exit(f"upload {rel}: board wrote {body.get('bytes')} bytes, expected {len(gz_body)} -- not committed")

    print("Committing (switching the live console to the new build)...")
    check(session.post(f"{base}/api/web/commit", timeout=30), "commit")

    print("Verifying every file through the live server...")
    bad = []
    for path in files:
        rel = path.relative_to(DIST_DIR).as_posix()
        url = f"{base}/" if rel == "index.html" else f"{base}/{rel}"
        r = requests.get(url, timeout=30)  # requests undoes Content-Encoding: gzip
        if r.status_code != 200 or r.content != path.read_bytes():
            bad.append(f"{rel} (HTTP {r.status_code}, {len(r.content)} bytes)")
    if bad:
        sys.exit("deployed, but these files don't match the build:\n  " + "\n  ".join(bad))
    print(f"Deployed and verified {len(files)} files. Admin console: {base}/")


if __name__ == "__main__":
    main()
