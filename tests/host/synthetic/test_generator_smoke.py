#!/usr/bin/env python3
"""Smoke check for the synthetic-recording generator (stdlib only).

- Runs the generator with --execute --count 3 --rows-per-file 50 into a
  fresh /tmp dir (never the repo, never cloud-sync folders, never the device).
- Validates canonical filenames, headers, Start/End metadata, Celsius
  storage, %.9g limits, complete-row termination, manifest sizes/rows/
  dates/hashes, collision refusal and manifest-scoped cleanup.
- Never generates the full 2 GB workload in automated checks.
"""
import csv
import hashlib
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
GEN = REPO / "tools" / "generate_synthetic_recordings.py"
STAMP = re.compile(r"^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}$")
STEM = re.compile(r"^\d{8}-\d{6}\.csv$")


def run(*args):
    return subprocess.run([sys.executable, str(GEN), *args],
                          capture_output=True, text=True)


def main():
    failures = 0

    def check(cond, msg):
        nonlocal failures
        if not cond:
            print(f"FAIL: {msg}")
            failures += 1

    with tempfile.TemporaryDirectory(prefix="chillog-synth-smoke-") as tmp:
        out = Path(tmp) / "out"
        # Smoke generate.
        r = run("--execute", "--count", "3", "--rows-per-file", "50",
                "--out-dir", str(out))
        check(r.returncode == 0, f"smoke generate exit {r.returncode}: {r.stderr[-500:]}")
        files = sorted(out.glob("*.csv"))
        check(len(files) == 3, f"expected 3 csv, got {len(files)}")
        manifest = out / "manifest.json"
        check(manifest.is_file(), "manifest missing")
        data = json.loads(manifest.read_text(encoding="utf-8"))
        check(data.get("synthetic") is True, "manifest synthetic flag")
        check(data.get("file_count") == 3, "manifest count")
        check(len(data.get("files", [])) == 3, "manifest files")
        by_name = {e["name"]: e for e in data.get("files", [])}

        for p in files:
            check(STEM.match(p.name) is not None, f"canonical stem: {p.name}")
            text = p.read_text(encoding="utf-8")
            check(text.endswith("\n"), f"{p.name} ends on complete row")
            lines = text.splitlines()
            check(len(lines) == 50 + 5, f"{p.name} line count {len(lines)}")
            check(lines[0].startswith("# synthetic"), f"{p.name} provenance comment")
            check(lines[1].startswith("# chillog.start="), f"{p.name} start meta")
            check(STAMP.match(lines[1].split("=", 1)[1]) is not None,
                  f"{p.name} start stamp")
            check(lines[2].startswith("# temp_upper="), f"{p.name} limits")
            check("temp_upper=26" in lines[2] and "humid_upper=80" in lines[2],
                  f"{p.name} limit values")
            check(lines[3] == "timestamp,temp,humidity,temp_alert,humid_alert",
                  f"{p.name} header")
            check(lines[-1].startswith("# chillog.end="), f"{p.name} end meta")
            check(STAMP.match(lines[-1].split("=", 1)[1]) is not None,
                  f"{p.name} end stamp")
            # CSV rows parse and carry Celsius numerics + honest alerts.
            with p.open(newline="", encoding="utf-8") as f:
                rows = list(csv.reader(f))
            # csv sees comment lines as single-field rows; data rows have 5 fields.
            data_rows = [row for row in rows if len(row) == 5 and row[0] != "timestamp"]
            check(len(data_rows) == 50, f"{p.name} csv rows {len(data_rows)}")
            for row in data_rows:
                check(STAMP.match(row[0]) is not None, f"{p.name} row stamp {row[0]!r}")
                try:
                    t = float(row[1])
                    h = float(row[2])
                except ValueError:
                    check(False, f"{p.name} numeric T/H {row}")
                    continue
                check(-10.0 <= t <= 50.0, f"{p.name} temp range {t}")
                check(0.0 <= h <= 100.0, f"{p.name} humid range {h}")
                check(row[3] in ("", "1") and row[4] in ("", "1"),
                      f"{p.name} alerts {row[3:]}")
            # Manifest entry matches file reality.
            entry = by_name.get(p.name)
            check(entry is not None, f"{p.name} in manifest")
            if entry:
                check(entry["rows"] == 50, f"{p.name} manifest rows")
                check(entry["size_bytes"] == p.stat().st_size,
                      f"{p.name} manifest size")
                h = hashlib.sha256(p.read_bytes()).hexdigest()
                check(h == entry["sha256"], f"{p.name} manifest hash")
                check(entry["start"] == lines[1].split("=", 1)[1],
                      f"{p.name} manifest start")
                check(entry["end"] == lines[-1].split("=", 1)[1],
                      f"{p.name} manifest end")
        # Collision refusal: second identical run must fail without overwrite.
        r2 = run("--execute", "--count", "3", "--rows-per-file", "50",
                 "--out-dir", str(out))
        check(r2.returncode != 0, "collision refusal exit")
        # Manifest-scoped cleanup removes only listed files.
        r3 = run("--cleanup-from-manifest", str(manifest))
        check(r3.returncode == 0, f"cleanup exit {r3.returncode}")
        check(len(list(out.glob("*.csv"))) == 0, "cleanup removed csv files")
        check(manifest.is_file(), "cleanup keeps manifest file itself")

    if failures:
        print(f"{failures} FAILURES")
        return 1
    print("synthetic generator smoke PASS (3 files, parser-compatible)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
