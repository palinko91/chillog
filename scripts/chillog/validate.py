"""Validate this workflow without network, subprocesses, installs or hardware."""
from __future__ import annotations

import ast
import re
import sys
from pathlib import Path

from common import ROOT, emit, frontmatter, load_json, read_local

SKILLS = {
    "esp32-firmware-engineer", "lvgl-ui", "lvgl-integration", "embedded-debug-entry",
    "embedded-serial-log-debug", "battery-charger-fuel-gauge-integration",
    "sensor-driver-integration", "chillog-delivery",
}
REQUIRED = (
    "AGENTS.md", "OPENCODE_START.md", "opencode.json",
    "docs/agent-workflow/SECURITY.md", "docs/agent-workflow/WORKFLOW.md",
    "docs/agent-workflow/CURRENT_STATE.md", "docs/agent-workflow/DECISIONS.md",
    "docs/agent-workflow/TASK_TEMPLATE.md", "docs/agent-workflow/EVIDENCE_TEMPLATE.md",
    "docs/agent-workflow/UPSTREAM_REVIEW.md", "docs/agent-workflow/sources.lock.json",
    "docs/agent-workflow/SKILLS.md", "docs/agent-workflow/THIRD_PARTY_NOTICES.md",
    "docs/agent-workflow/licenses/aix-skills-MIT.txt", "docs/agent-workflow/licenses/lvgl-ui-MIT.txt",
    "docs/hardware/BASELINE.md", "docs/hardware/POWER_REVIEW.md", "docs/hardware/pinmap.json",
    "scripts/chillog/common.py", "scripts/chillog/compatibility.py", "scripts/chillog/idf_tool.py",
)
ALLOWED_IMPORTS = {
    "__future__", "argparse", "ast", "csv", "json", "os", "pathlib", "re", "signal",
    "stat", "subprocess", "sys", "threading", "common", "compatibility",
}


def inspect(root: Path) -> dict:
    errors = []
    counts = {"skills": 0, "agents": 0, "commands": 0, "helpers": 0}

    def require(condition, message):
        if not condition:
            errors.append(message)

    for relative in REQUIRED:
        try:
            require(bool(read_local(root, relative).strip()), f"Empty file: {relative}")
        except (ValueError, OSError) as exc:
            errors.append(str(exc))
    try:
        config = load_json(root, "opencode.json")
        p = config.get("permission", {})
        require(config.get("default_agent") == "chillog", "Default agent must be chillog")
        require(config.get("autoupdate") is False, "Automatic update checks must be disabled")
        require(config.get("share") == "disabled", "Session sharing must be disabled")
        require(not any(k in config for k in ("model", "small_model", "provider")), "Do not override the user's provider/model")
        require(p.get("*") == "deny", "Unknown tools must be denied")
        require(p.get("bash", {}).get("*") == "ask", "Default shell execution must ask")
        expected_safe = {f"{py} scripts/chillog/{name}.py" for py in ("python", "python3") for name in ("validate", "compatibility")}
        actual_safe = {k for k, v in p.get("bash", {}).items() if v == "allow"}
        require(actual_safe == expected_safe, "Only the exact offline checker commands may be shell-allowed")
        require(p.get("task", {}).get("*") == "deny", "Unbounded subagent delegation must be denied")
        require(p.get("task", {}).get("chillog-review") == "ask", "Review delegation must be explicit")
        require(p.get("skill", {}).get("*") == "deny", "Unreviewed skills must not be auto-trusted")
        require({k for k,v in p.get("skill", {}).items() if v == "allow"} == SKILLS, "Skill allowlist differs from reviewed set")
        for pattern in ("AGENTS.md", "opencode.json", ".opencode/*", "scripts/chillog/*", "docs/agent-workflow/SECURITY.md", "docs/agent-workflow/toolchain.json"):
            require(p.get("edit", {}).get(pattern) == "ask", f"Guard edits must ask: {pattern}")
            require(p.get("edit", {}).get("*/" + pattern) == "ask", f"Absolute-path guard edits must ask: {pattern}")
        for pattern in ("*.env", "*.env.*", "*.key", "*.pem", "**/secrets/*"):
            require(p.get("read", {}).get(pattern) == "deny", f"Secret read must be denied: {pattern}")
        review = config.get("agent", {}).get("chillog-review", {}).get("permission", {})
        require(review.get("read") == p.get("read"), "Reviewer must preserve secret-file read exclusions")
        for tool in ("*", "edit", "bash", "task", "webfetch", "websearch"):
            require(review.get(tool) == "deny", f"Reviewer capability must be denied: {tool}")
        require("mcp" not in config and "plugin" not in config, "Do not auto-enable MCP or plugins")
    except (OSError, ValueError, TypeError, AttributeError) as exc:
        errors.append(f"Invalid OpenCode policy: {exc}")

    base = root / ".opencode" / "skills"
    try:
        require({p.name for p in base.iterdir() if p.is_dir()} == SKILLS, "Unexpected or missing skill directories")
    except OSError as exc:
        errors.append(str(exc))
    for name in sorted(SKILLS):
        relative = f".opencode/skills/{name}/SKILL.md"
        try:
            text = read_local(root, relative)
            meta = frontmatter(text)
            require(set(meta) == {"name", "description"}, f"Unexpected skill metadata: {name}")
            require(meta.get("name") == name, f"Skill name/directory mismatch: {name}")
            require(bool(re.fullmatch(r"[a-z0-9]+(?:-[a-z0-9]+)*", name)) and len(name) <= 64, f"Invalid skill name: {name}")
            require(isinstance(meta.get("description"), str) and 1 <= len(meta["description"]) <= 1024, f"Invalid skill description: {name}")
            require(len(text.splitlines()) < 500 and "[TODO" not in text, f"Unfinished or oversized skill: {name}")
            for target in re.findall(r"\]\((references/[^)#]+)\)", text):
                read_local(root, f".opencode/skills/{name}/{target}")
            counts["skills"] += 1
        except (OSError, ValueError, TypeError) as exc:
            errors.append(f"{relative}: {exc}")

    for kind, required in (("agents", {"chillog", "chillog-review"}), ("commands", {"chillog-start", "chillog-plan", "chillog-work", "chillog-check", "chillog-review", "chillog-handoff"})):
        directory = root / ".opencode" / kind
        try:
            paths = list(directory.glob("*.md"))
            require({p.stem for p in paths} == required, f"Unexpected {kind} set")
            for path in paths:
                meta = frontmatter(read_local(root, str(path.relative_to(root))))
                require(bool(meta.get("description")), f"Missing description: {path.name}")
                if kind == "agents":
                    require(meta.get("mode") == ("primary" if path.stem == "chillog" else "subagent"), f"Wrong agent mode: {path.name}")
                else:
                    require(meta.get("agent") in ("chillog", "chillog-review"), f"Unknown command agent: {path.name}")
                    text = read_local(root, str(path.relative_to(root)))
                    require(not re.search(r"!`|!\$\(", text), f"Do not embed shell execution in commands: {path.name}")
                counts[kind] += 1
        except (OSError, ValueError) as exc:
            errors.append(f"{kind}: {exc}")

    for path in sorted((root / "scripts" / "chillog").glob("*.py")):
        try:
            relative = str(path.relative_to(root))
            tree = ast.parse(read_local(root, relative), filename=relative)
            for node in ast.walk(tree):
                modules = [a.name.split(".")[0] for a in node.names] if isinstance(node, ast.Import) else [node.module.split(".")[0]] if isinstance(node, ast.ImportFrom) and node.module else []
                for module in modules:
                    require(module in ALLOWED_IMPORTS, f"Unexpected helper import {module}: {relative}")
                if isinstance(node, ast.Call):
                    if isinstance(node.func, ast.Name):
                        require(node.func.id not in ("eval", "exec", "__import__"), f"Dynamic execution: {relative}")
                    if isinstance(node.func, ast.Attribute) and isinstance(node.func.value, ast.Name):
                        owner, method = node.func.value.id, node.func.attr
                        require(not (owner == "os" and method in ("system", "popen")), f"Shell execution: {relative}")
                        if owner == "subprocess" and method in ("Popen", "run", "call", "check_call", "check_output"):
                            require(path.name == "idf_tool.py" and method == "Popen", f"Unexpected child-process site: {relative}")
                            require(any(k.arg == "shell" and isinstance(k.value, ast.Constant) and k.value.value is False for k in node.keywords), f"Missing shell=False: {relative}")
            counts["helpers"] += 1
        except (OSError, ValueError, SyntaxError) as exc:
            errors.append(str(exc))
    for path in list((root / "scripts" / "chillog").glob("*.sh")) + [root / ".opencode/skills/esp32-firmware-engineer/validate.sh"]:
        try:
            text = read_local(root, str(path.relative_to(root)))
            require("set -euo pipefail" in text and "exec python3" in text, f"Invalid launcher: {path.name}")
            require(not re.search(r"\b(?:pip|curl|wget|git|eval|source)\b", text), f"Unexpected launcher command: {path.name}")
            require("/Users/" not in text and "quick_validate.py" not in text, f"External validator dependency: {path.name}")
        except (OSError, ValueError) as exc:
            errors.append(str(exc))
    try:
        pin = load_json(root, "docs/hardware/pinmap.json")
        require(pin.get("i2c", {}).get("scl") == 20 and pin.get("i2c", {}).get("sda") == 19, "I2C baseline must be SCL20/SDA19")
        require({8,9}.issubset(set(pin.get("lcd", {}).get("data", []))), "LCD pin reservation missing")
        require("NOT APPROVED" in read_local(root, "docs/hardware/POWER_REVIEW.md"), "Do not silently approve battery proposal")
    except (OSError, ValueError, TypeError) as exc:
        errors.append(str(exc))
    return {"status": "PASS" if not errors else "FAIL", "scope": "offline workflow structure and reviewed guardrails only",
            "network_used": False, "hardware_used": False, "counts": counts, "errors": errors}


def main() -> int:
    if len(sys.argv) != 1:
        emit({"status": "REFUSED", "reason": "No arguments accepted"})
        return 2
    result = inspect(ROOT)
    emit(result)
    return 0 if result["status"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(main())
