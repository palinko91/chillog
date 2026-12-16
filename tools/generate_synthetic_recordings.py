#!/usr/bin/env python3
"""Chillog synthetic-recording stress generator (standard library only).

Produces a reproducible set of recognized Chillog CSV sessions for storage
stress evaluation. Each file mirrors the production on-target format:

- canonical stem filename ``YYYYMMDD-HHMMSS.csv`` (compact start stem from
  ``main/log_session.h``; finalized name, never the in-progress ``-.csv``),
- ``# chillog.start=YYYY-MM-DD HH:MM:SS`` metadata (``main/log_period.c``),
- threshold comment ``# temp_upper=...`` with ``%.9g`` limit formatting
  (``main/recorder.c``; Celsius storage, never converted),
- header ``timestamp,temp,humidity,temp_alert,humid_alert``,
- rows ``YYYY-MM-DD HH:MM:SS,%.2f,%.2f,<1 or empty>,<1 or empty>`` (Celsius),
- footer ``# chillog.end=YYYY-MM-DD HH:MM:SS``,
- leading provenance comment ``# synthetic ...`` which the firmware CSV
  parser ignores (only ``# chillog.`` lines are metadata; verified in
  ``main/chart_manager.c``).

Determinism: file ``i`` starts at BASE_START + i*START_STEP and advances
ROW_STEP per row; temperature/humidity are closed-form sinusoids plus a
deterministic wiggle (no RNG, no wall clock in file contents).

Safety contract (enforced by this script):
- dry-run by default; nothing is written without ``--execute``,
- refuses to run when any target filename already exists (no overwrite),
- checks host free space and preserves ``--headroom-bytes`` headroom,
- never formats media and never deletes recordings except via the explicit
  manifest-scoped ``--cleanup-from-manifest`` path (which deletes only the
  files listed in that manifest, never a blanket directory wipe),
- default output is a dedicated host directory outside Git and cloud-sync folders
  (``/tmp/chillog-synthetic-recordings``), never the connected device.

Full workload (2000 x ~1 MiB, ~2 GiB total, ~6.7% of the 29.1 GiB card)::

    python3 tools/generate_synthetic_recordings.py --execute
    python3 tools/generate_synthetic_recordings.py --execute --count 2000

Smoke workload for automated checks (small, fast, bounded)::

    python3 tools/generate_synthetic_recordings.py --execute --count 3 --rows-per-file 20

Copy into the card's Chillog directory ONLY while the device is powered
OFF (card reader on the host; never copy to a live-mounted card)::

    sudo mount /dev/<card-partition> /mnt/card
    mkdir -p /mnt/card/chillog
    cp /tmp/chillog-synthetic-recordings/*.csv /mnt/card/chillog/
    sync && sudo umount /mnt/card

Manifest-scoped cleanup (deletes only files listed in the manifest)::

    python3 tools/generate_synthetic_recordings.py --cleanup-from-manifest \\
        /tmp/chillog-synthetic-recordings/manifest.json

Near-full behavior is tested on small disposable filesystem images, never
by filling the physical 32 GB card; see the module docstring for the
``mkfs`` + ``mount -o loop`` recipe used in stress validation.
"""

from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import math
import os
import shutil
import sys
from pathlib import Path

GENERATOR_VERSION = "1.0.0"
DEFAULT_OUT_DIR = Path("/tmp/chillog-synthetic-recordings")
DEFAULT_COUNT = 2000
DEFAULT_TARGET_BYTES = 1024 * 1024  # ~1 MiB per recording
DEFAULT_ROW_STEP_S = 2
DEFAULT_START_STEP_S = 3600  # one hour between file starts -> unique stems
DEFAULT_BASE_START = datetime.datetime(2026, 1, 1, 0, 0, 0)
DEFAULT_HEADROOM_BYTES = 512 * 1024 * 1024
# Approximate usable bytes of the 32 GB FAT32 card seen on target
# (30525952 KB reported by firmware; kept as documentation only).
CARD_TOTAL_BYTES = 30525952 * 1024

TEMP_UPPER = 26.0
TEMP_LOWER = 0.0
HUMID_UPPER = 80.0
HUMID_LOWER = 20.0


def fmt_g(v: float) -> str:
    """Mirror production ``%.9g`` limit formatting."""
    return f"{v:.9g}"


def synth_sample(abs_sec: int, row_idx: int, file_idx: int) -> tuple[float, float]:
    """Deterministic realistic T/H in Celsius/%."""
    day_phase = (abs_sec % 86400) / 86400.0 * 2.0 * math.pi
    temp = 22.5 + 3.0 * math.sin(day_phase)
    temp += (((row_idx * 37 + file_idx * 11) % 100) / 100.0) * 0.4 - 0.2
    humid = 52.0 + 8.0 * math.sin(day_phase + 1.0)
    humid += (((row_idx * 53 + file_idx * 29) % 100) / 100.0) * 1.0 - 0.5
    # Clamp to plausible sensor range (production clamps humidity 0..100).
    if humid < 0.0:
        humid = 0.0
    if humid > 100.0:
        humid = 100.0
    return round(temp, 2), round(humid, 2)


def file_plan(file_idx: int, base: datetime.datetime, start_step_s: int) -> datetime.datetime:
    return base + datetime.timedelta(seconds=file_idx * start_step_s)


def stem_for(start: datetime.datetime) -> str:
    return start.strftime("%Y%m%d-%H%M%S")


def stamp_for(dt: datetime.datetime) -> str:
    return dt.strftime("%Y-%m-%d %H:%M:%S")


def estimate_required(count: int, target_bytes: int, rows_override: int | None) -> int:
    if rows_override is not None:
        # ~38 bytes/row upper bound + 512 bytes header/footer slack.
        return count * (rows_override * 40 + 512)
    return count * target_bytes + 65536  # manifest + slack


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        description="Generate reproducible synthetic Chillog CSV recordings.",
        epilog="Default is a dry-run plan. Pass --execute to write files. "
        "Never writes to the device; copy to /mnt/card/chillog only with the "
        "device powered OFF.",
    )
    p.add_argument("--out-dir", type=Path, default=DEFAULT_OUT_DIR)
    p.add_argument("--count", type=int, default=DEFAULT_COUNT)
    p.add_argument("--target-bytes", type=int, default=DEFAULT_TARGET_BYTES)
    p.add_argument("--rows-per-file", type=int, default=None,
                   help="Exact rows per file (smoke only); default: fill to --target-bytes.")
    p.add_argument("--row-step-s", type=int, default=DEFAULT_ROW_STEP_S)
    p.add_argument("--start-step-s", type=int, default=DEFAULT_START_STEP_S)
    p.add_argument("--base-start", type=str,
                   default=DEFAULT_BASE_START.strftime("%Y-%m-%d %H:%M:%S"))
    p.add_argument("--headroom-bytes", type=int, default=DEFAULT_HEADROOM_BYTES)
    p.add_argument("--manifest-name", type=str, default="manifest.json")
    p.add_argument("--execute", action="store_true",
                   help="Actually write files (without it: dry-run plan only).")
    p.add_argument("--cleanup-from-manifest", type=Path, default=None,
                   help="Delete only files listed in the given manifest; nothing else.")
    return p


def dry_run_plan(args: argparse.Namespace, base: datetime.datetime) -> dict:
    first = file_plan(0, base, args.start_step_s)
    last = file_plan(args.count - 1, base, args.start_step_s)
    if args.rows_per_file is not None:
        per = f"{args.rows_per_file} rows/file (smoke override)"
        required = estimate_required(args.count, args.target_bytes, args.rows_per_file)
    else:
        per = f"~{args.target_bytes} bytes/file (fill to target, complete rows)"
        required = estimate_required(args.count, args.target_bytes, None)
    pct_card = 100.0 * required / CARD_TOTAL_BYTES
    return {
        "count": args.count,
        "per_file": per,
        "required_bytes": required,
        "pct_of_29_1gib_card": round(pct_card, 2),
        "first_stem": stem_for(first) + ".csv",
        "last_stem": stem_for(last) + ".csv",
        "out_dir": str(args.out_dir),
    }


def cleanup_manifest(manifest_path: Path) -> int:
    data = json.loads(manifest_path.read_text(encoding="utf-8"))
    files = data.get("files", [])
    root = manifest_path.parent
    removed = 0
    for entry in files:
        name = entry.get("name", "")
        # Strict basename confinement: never follow directories or qualifiers.
        if not name or "/" in name or "\\" in name or name.startswith("sd:"):
            print(f"skip unsafe entry: {name!r}", file=sys.stderr)
            continue
        if not name.endswith(".csv"):
            print(f"skip non-csv entry: {name!r}", file=sys.stderr)
            continue
        target = root / name
        # Resolve and confine inside the manifest directory.
        try:
            target_resolved = target.resolve()
            root_resolved = root.resolve()
        except OSError as exc:
            print(f"skip unresolvable {name}: {exc}", file=sys.stderr)
            continue
        if target_resolved.parent != root_resolved:
            print(f"skip escaping entry: {name!r}", file=sys.stderr)
            continue
        if target_resolved.is_file():
            target_resolved.unlink()
            removed += 1
    print(f"removed {removed}/{len(files)} manifest files from {root}")
    return 0


def generate(args: argparse.Namespace) -> int:
    try:
        base = datetime.datetime.strptime(args.base_start, "%Y-%m-%d %H:%M:%S")
    except ValueError:
        print(f"invalid --base-start: {args.base_start!r}", file=sys.stderr)
        return 2
    if args.count <= 0 or args.count > 100000:
        print("invalid --count (1..100000)", file=sys.stderr)
        return 2
    if args.rows_per_file is not None and not (1 <= args.rows_per_file <= 200000):
        print("invalid --rows-per-file (1..200000)", file=sys.stderr)
        return 2
    if args.target_bytes <= 0 or args.row_step_s <= 0 or args.start_step_s <= 0:
        print("invalid size/step arguments", file=sys.stderr)
        return 2

    plan = dry_run_plan(args, base)
    print(json.dumps({"dry_run_plan": plan}, indent=2))

    # Free-space headroom check against the output filesystem.
    out_parent = args.out_dir.parent if args.out_dir.suffix else args.out_dir
    try:
        out_parent.mkdir(parents=True, exist_ok=True)
    except OSError as exc:
        print(f"cannot prepare output parent: {exc}", file=sys.stderr)
        return 1
    try:
        usage = shutil.disk_usage(out_parent)
    except OSError as exc:
        print(f"cannot stat output filesystem: {exc}", file=sys.stderr)
        return 1
    required = plan["required_bytes"]
    if usage.free < required + args.headroom_bytes:
        print(
            f"refusing: free {usage.free} < required {required} + "
            f"headroom {args.headroom_bytes}",
            file=sys.stderr,
        )
        return 1

    if not args.execute:
        print("dry-run only (pass --execute to write files)")
        return 0

    # Refuse collisions before writing anything.
    targets: list[Path] = []
    for i in range(args.count):
        stem = stem_for(file_plan(i, base, args.start_step_s)) + ".csv"
        targets.append(args.out_dir / stem)
    args.out_dir.mkdir(parents=True, exist_ok=True)
    for t in targets:
        if t.exists():
            print(f"refusing: target already exists (no overwrite): {t}", file=sys.stderr)
            return 1
    manifest_path = args.out_dir / args.manifest_name
    if manifest_path.exists():
        print(f"refusing: manifest already exists (no overwrite): {manifest_path}",
              file=sys.stderr)
        return 1

    entries = []
    total_bytes = 0
    for idx, target in enumerate(targets):
        start_dt = file_plan(idx, base, args.start_step_s)
        start_s = stamp_for(start_dt)
        # Exclusive create: second collision guard (no overwrite, no truncation).
        try:
            fd = os.open(target, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o644)
        except FileExistsError:
            print(f"refusing: collision during run: {target}", file=sys.stderr)
            return 1
        rows = 0
        h = hashlib.sha256()
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as f:
            def w(line: str) -> None:
                f.write(line)
                h.update(line.encode("utf-8"))

            w("# synthetic chillog stress fixture - synthetic data, ignore for analysis\n")
            w(f"# chillog.start={start_s}\n")
            w(f"# temp_upper={fmt_g(TEMP_UPPER)},temp_lower={fmt_g(TEMP_LOWER)},"
              f"humid_upper={fmt_g(HUMID_UPPER)},humid_lower={fmt_g(HUMID_LOWER)}\n")
            w("timestamp,temp,humidity,temp_alert,humid_alert\n")
            cur = start_dt
            if args.rows_per_file is not None:
                want_rows: int | None = args.rows_per_file
            else:
                want_rows = None
            # Fill until the byte target is met, always ending on a full row.
            while True:
                if want_rows is not None and rows >= want_rows:
                    break
                if want_rows is None and f.tell() >= args.target_bytes:
                    break
                abs_sec = int(cur.timestamp())
                temp, humid = synth_sample(abs_sec, rows, idx)
                ta = "1" if (temp > TEMP_UPPER or temp < TEMP_LOWER) else ""
                ha = "1" if (humid > HUMID_UPPER or humid < HUMID_LOWER) else ""
                w(f"{stamp_for(cur)},{temp:.2f},{humid:.2f},{ta},{ha}\n")
                rows += 1
                cur += datetime.timedelta(seconds=args.row_step_s)
                # Absolute safety cap for pathological targets.
                if rows > 200000:
                    break
            end_s = stamp_for(cur - datetime.timedelta(seconds=args.row_step_s)) if rows else start_s
            w(f"# chillog.end={end_s}\n")
        size = target.stat().st_size
        total_bytes += size
        entries.append({
            "name": target.name,
            "size_bytes": size,
            "rows": rows,
            "start": start_s,
            "end": end_s,
            "sha256": h.hexdigest(),
        })
        if (idx + 1) % 200 == 0 or idx + 1 == len(targets):
            print(f"wrote {idx + 1}/{len(targets)} ...")

    manifest = {
        "generator": "tools/generate_synthetic_recordings.py",
        "version": GENERATOR_VERSION,
        "synthetic": True,
        "provenance": "deterministic synthetic T/H; Celsius storage; %.9g limits; "
                      "ignored '# synthetic' CSV comment",
        "params": {
            "count": args.count,
            "target_bytes": args.target_bytes,
            "rows_per_file": args.rows_per_file,
            "row_step_s": args.row_step_s,
            "start_step_s": args.start_step_s,
            "base_start": args.base_start,
        },
        "total_bytes": total_bytes,
        "file_count": len(entries),
        "files": entries,
    }
    # Exclusive create for the manifest as well.
    try:
        mfd = os.open(manifest_path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o644)
    except FileExistsError:
        print(f"refusing: manifest collision: {manifest_path}", file=sys.stderr)
        return 1
    with os.fdopen(mfd, "w", encoding="utf-8") as mf:
        json.dump(manifest, mf, indent=2)
        mf.write("\n")
    print(f"done: {len(entries)} files, {total_bytes} bytes; manifest {manifest_path}")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.cleanup_from_manifest is not None:
        return cleanup_manifest(args.cleanup_from_manifest)
    return generate(args)


if __name__ == "__main__":
    raise SystemExit(main())
