"""Compare local files with the recorded Chillog baseline. Never fetch a matrix."""
from __future__ import annotations

import csv
import re
import sys
from pathlib import Path

from common import ROOT, emit, load_json, read_local


def locked_versions(text: str) -> dict:
    result = {}
    name = None
    in_dependencies = False
    for line in text.splitlines():
        if line == "dependencies:":
            in_dependencies = True
            continue
        if in_dependencies and line and not line.startswith(" "):
            break
        if not in_dependencies:
            continue
        match = re.fullmatch(r"  ([A-Za-z0-9_./-]+):", line)
        if match:
            name = match.group(1)
            if name in result:
                raise ValueError(f"Duplicate dependency: {name}")
            result[name] = None
        version = re.fullmatch(r"    version: ['\"]?([0-9]+\.[0-9]+\.[0-9]+)(?:[~+-][0-9A-Za-z.]+)?['\"]?", line)
        if version and name:
            if result[name] is not None:
                raise ValueError(f"Duplicate version: {name}")
            result[name] = version.group(1)
    return result


def partitions(text: str) -> list:
    rows = []
    names = set()
    previous_end = 0
    for row in csv.reader(line for line in text.splitlines() if line.strip() and not line.lstrip().startswith("#")):
        if len(row) < 5:
            raise ValueError("Incomplete partition row")
        name, kind, subtype, offset, size = [value.strip() for value in row[:5]]
        if name in names:
            raise ValueError("Duplicate partition")
        names.add(name)
        start, length = int(offset, 0), int(size, 0)
        if start < previous_end or length <= 0 or start + length > 16 * 1024 * 1024:
            raise ValueError("Overlapping, invalid or oversized partition")
        previous_end = start + length
        flags = ",".join(value.strip() for value in row[5:] if value.strip())
        rows.append({"name": name, "type": kind, "subtype": subtype, "offset": start, "size": length, "flags": flags})
    return rows


def inspect(root: Path) -> dict:
    baseline = load_json(root, "docs/agent-workflow/toolchain.json")
    observed = {}
    problems = []
    try:
        config = read_local(root, "sdkconfig")
        # Capability/preference flags (e.g. SECURE_BOOT_V2_RSA_SUPPORTED) are not enables.
        if re.search(r'^CONFIG_SECURE_(?:BOOT|FLASH_ENC_ENABLED|ENABLE_SECURE_ROM_DL_MODE|DISABLE_ROM_DL_MODE)=y$', config, re.M):
            problems.append("Security provisioning options are outside this runner's supported baseline")
        targets = re.findall(r'^CONFIG_IDF_TARGET="([a-z0-9]+)"$', config, re.M)
        flash = re.findall(r'^CONFIG_ESPTOOLPY_FLASHSIZE="([0-9]+MB)"$', config, re.M)
        if targets != [baseline["target"]]:
            problems.append("sdkconfig target missing, duplicated, or changed")
        if flash != [baseline["flash_size"]]:
            problems.append("sdkconfig flash size missing, duplicated, or changed")
        layout = partitions(read_local(root, "partitions.csv"))
        if layout != baseline["partition_table"]:
            problems.append("Partition layout changed; review bootloader/storage/flash implications first")
        if re.findall(r'^CONFIG_PARTITION_TABLE_FILENAME="([^"]+)"$', config, re.M) != ["partitions.csv"]:
            problems.append("Custom partition-table selection changed or is ambiguous")
        versions = locked_versions(read_local(root, "dependencies.lock"))
        for name, expected in baseline["dependencies"].items():
            if versions.get(name) != expected:
                problems.append(f"Recorded dependency changed or missing: {name}")
        header = None
        for candidate in ("components/lvgl/include/lvgl/lv_version.h",
                          "components/lvgl/lv_version.h"):
            try:
                header = read_local(root, candidate)
                break
            except (OSError, ValueError):
                continue
        if header is None:
            raise ValueError("Missing vendored LVGL version header")
        numbers = []
        for part in ("MAJOR", "MINOR", "PATCH"):
            values = re.findall(r"^#define LVGL_VERSION_" + part + r"\s+(\d+)\s*$", header, re.M)
            if len(values) != 1:
                raise ValueError("Ambiguous vendored LVGL version")
            numbers.append(values[0])
        lvgl = ".".join(numbers)
        if lvgl != baseline["dependencies"]["lvgl/lvgl"]:
            problems.append("Vendored LVGL and dependency baseline differ")
        observed = {"target": targets, "flash_size": flash,
                    "locked_versions": versions, "vendored_lvgl": lvgl, "partitions": layout}
    except (OSError, ValueError, KeyError, TypeError) as exc:
        problems.append(str(exc))
    return {"status": "BASELINE_MATCH" if not problems else "BLOCKED",
            "scope": "local version agreement only; not a firmware build or compatibility certification",
            "network_used": False, "observed": observed, "problems": problems}


def main() -> int:
    if len(sys.argv) != 1:
        emit({"status": "REFUSED", "reason": "No arguments accepted; checks the containing project only"})
        return 2
    try:
        result = inspect(ROOT)
    except (OSError, ValueError, KeyError, TypeError) as exc:
        emit({"status": "BLOCKED", "reason": str(exc)})
        return 3
    emit(result)
    return 0 if result["status"] == "BASELINE_MATCH" else 3


if __name__ == "__main__":
    raise SystemExit(main())
