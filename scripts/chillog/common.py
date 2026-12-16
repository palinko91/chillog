"""Small, offline-only helpers. No dependency installation or shell execution."""
from __future__ import annotations

import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MAX_TEXT_BYTES = 2 * 1024 * 1024


def read_local(root: Path, relative: str) -> str:
    """Read bounded UTF-8 data inside root; reject escapes and symlink inputs."""
    root = root.resolve()
    raw = root / relative
    if raw.is_symlink():
        raise ValueError(f"Symlink input refused: {relative}")
    path = raw.resolve()
    if not path.is_relative_to(root):
        raise ValueError(f"Path escapes project: {relative}")
    if not path.is_file() or path.stat().st_size > MAX_TEXT_BYTES:
        raise ValueError(f"Missing, non-file, or oversized input: {relative}")
    return path.read_text(encoding="utf-8-sig")


def load_json(root: Path, relative: str) -> dict:
    def unique(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise ValueError(f"Duplicate JSON key: {key}")
            result[key] = value
        return result
    def reject_constant(value):
        raise ValueError(f"Non-finite JSON constant: {value}")
    value = json.loads(read_local(root, relative), object_pairs_hook=unique, parse_constant=reject_constant)
    if not isinstance(value, dict):
        raise ValueError(f"Expected JSON object: {relative}")
    return value


def frontmatter(text: str) -> dict:
    """Parse our deliberately small YAML subset, never arbitrary YAML tags."""
    lines = text.splitlines()
    if not lines or lines[0] != "---":
        raise ValueError("Missing frontmatter")
    try:
        end = lines.index("---", 1)
    except ValueError as exc:
        raise ValueError("Unclosed frontmatter") from exc
    result = {}
    for line in lines[1:end]:
        if not line.strip():
            continue
        match = re.fullmatch(r"([a-z_]+): (.+)", line)
        if not match:
            raise ValueError("Use flat key/value frontmatter, with quoted descriptions")
        key, raw = match.groups()
        if key in result:
            raise ValueError(f"Duplicate frontmatter key: {key}")
        if raw.startswith('"'):
            value = json.loads(raw)
        elif raw in ("true", "false"):
            value = raw == "true"
        elif re.fullmatch(r"[a-z0-9]+(?:-[a-z0-9]+)*", raw):
            value = raw
        else:
            raise ValueError(f"Unsupported frontmatter scalar for {key}")
        result[key] = value
    return result


def emit(value: dict) -> None:
    # JSON quoting makes control characters and evidence boundaries explicit.
    print(json.dumps(value, ensure_ascii=True, indent=2))
