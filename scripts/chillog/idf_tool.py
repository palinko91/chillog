"""Plan fixed ESP-IDF actions; execution and hardware access are explicit opt-ins.

This is a guard against mistakes, not an OS sandbox or proof of user consent.
Building still executes trusted project CMake and trusted SDK Python code.
"""
from __future__ import annotations

import argparse
import os
import re
import signal
import stat
import subprocess
import sys
import threading
from pathlib import Path

from common import ROOT, emit, load_json, read_local
from compatibility import inspect

PORT_PATTERN = re.compile(r"(?:COM[1-9][0-9]{0,3}|/dev/tty(?:USB|ACM)[0-9]+|/dev/cu\.[A-Za-z0-9_.:-]+|/dev/serial/by-id/[A-Za-z0-9_.:-]+)")
OUTPUT_LIMIT = 4 * 1024 * 1024


def parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    p.add_argument("action", choices=("build", "flash", "monitor", "menuconfig", "doctor"))
    p.add_argument("--execute", action="store_true")
    p.add_argument("--trust-project-code", action="store_true")
    p.add_argument("--allow-hardware", action="store_true")
    p.add_argument("--port")
    p.add_argument("--baud", type=int, choices=(115200, 230400, 460800, 921600), default=115200)
    p.add_argument("--full-flash", action="store_true")
    p.add_argument("--ack-storage-overwrite", action="store_true")
    p.add_argument("--timeout", type=int, default=None)
    p.add_argument("--no-reset", action="store_true")
    return p


def sdk_script(environment: dict) -> Path:
    value = environment.get("IDF_PATH")
    if not value:
        raise ValueError("IDF_PATH is unset; open your trusted ESP-IDF environment manually")
    base = Path(value).expanduser().resolve()
    script = base / "tools" / "idf.py"
    if not script.is_file() or script.is_symlink():
        raise ValueError("Expected a regular tools/idf.py in the explicitly selected SDK")
    return script


def sdk_version(script: Path) -> str:
    version_file = script.parent / "cmake" / "version.cmake"
    if not version_file.is_file() or version_file.stat().st_size > 65536:
        raise ValueError("Cannot read trusted SDK version.cmake; no SDK code has been executed")
    text = version_file.read_text(encoding="utf-8")
    parts = []
    for part in ("MAJOR", "MINOR", "PATCH"):
        values = re.findall(r"set\(IDF_VERSION_" + part + r"\s+(\d+)\)", text)
        if len(values) != 1:
            raise ValueError("SDK version is ambiguous")
        parts.append(values[0])
    return ".".join(parts)


def effective_timeout(args) -> int:
    # Monitor keeps its 30 s default; longer captures must be requested
    # explicitly and are bounded to 300 s per run. Other actions keep the
    # 600 s default. Bounds, hardware and cleanup handling are unchanged.
    if args.timeout is None:
        return 30 if args.action == "monitor" else 600
    if not 1 <= args.timeout <= 1800:
        raise ValueError("Timeout must be between 1 and 1800 seconds")
    if args.action == "monitor" and args.timeout > 300:
        raise ValueError("Monitor capture is bounded to 300 seconds per run")
    return args.timeout


def make_plan(args, root: Path, environment: dict) -> dict:
    hardware = args.action in ("flash", "monitor")
    effective_timeout(args)
    if (args.no_reset) and args.action != "monitor":
        raise ValueError("No-reset only applies to monitor")
    if args.port and not PORT_PATTERN.fullmatch(args.port):
        raise ValueError("Invalid serial port; no shell fragments, URLs, or automatic detection")
    if hardware and not args.port:
        raise ValueError("Select the exact serial port explicitly")
    if not hardware and (args.port or args.allow_hardware):
        raise ValueError("Hardware options only apply to flash/monitor")
    if (args.full_flash or args.ack_storage_overwrite) and args.action != "flash":
        raise ValueError("Full-flash options only apply to flash")
    if args.full_flash and not args.ack_storage_overwrite:
        raise ValueError("Full flash includes SPIFFS: acknowledge storage overwrite explicitly")
    if args.ack_storage_overwrite and not args.full_flash:
        raise ValueError("Storage acknowledgement requires --full-flash")
    if args.execute and not args.trust_project_code:
        raise ValueError("Execution requires review of project/SDK code and --trust-project-code")
    if args.execute and hardware and not args.allow_hardware:
        raise ValueError("Hardware execution requires user authorization and --allow-hardware")
    if args.action == "doctor" and args.execute:
        raise ValueError("Doctor is read-only; omit --execute")
    root = root.resolve()
    build = root / "build" / "chillog-agent"
    if not build.resolve().is_relative_to(root) or build.is_symlink():
        raise ValueError("Build directory escapes the project or is a symlink")
    script = None
    reason = None
    version = None
    try:
        script = sdk_script(environment)
        version = sdk_version(script)
    except (OSError, ValueError) as exc:
        reason = str(exc)
    baseline = load_json(root, "docs/agent-workflow/toolchain.json")
    if version and version != baseline["dependencies"]["idf"]:
        reason = "SDK differs from the recorded ESP-IDF baseline; review and update evidence first"
    if args.execute:
        if reason:
            raise ValueError(reason)
        if inspect(root)["status"] != "BASELINE_MATCH":
            raise ValueError("Local compatibility check blocked; run compatibility.py for details")
        read_local(root, "CMakeLists.txt")
        if hardware and os.name != "nt":
            try:
                if not stat.S_ISCHR(os.stat(args.port).st_mode):
                    raise ValueError("Serial port is not a character device")
            except OSError as exc:
                raise ValueError("Selected serial port is unavailable") from exc
    action = "flash" if args.full_flash else ("app-flash" if args.action == "flash" else args.action)
    argv = [sys.executable, str(script) if script else "<IDF_PATH>/tools/idf.py",
            "-C", str(root), "-B", str(build)]
    if hardware:
        argv += ["-p", args.port, "-b", str(args.baud)]
    argv += [action]
    if args.action == "monitor" and args.no_reset:
        # Fixed SDK token: attach without resetting the target, so device
        # uptime is preserved across the capture. Requires explicit port.
        argv += ["--no-reset"]
    return {"status": "DRY_RUN", "action": args.action, "argv": argv,
            "sdk_version": version, "sdk_blocker": reason,
            "hardware": hardware, "storage_overwrite": bool(args.full_flash),
            "note": "No command executed. Flags are acknowledgements, not a security sandbox."}


def terminate(proc) -> None:
    try:
        if os.name == "posix":
            os.killpg(proc.pid, signal.SIGKILL)
        else:
            proc.kill()
    except (OSError, ProcessLookupError):
        pass


def run_process(argv: list, root: Path, environment: dict, timeout: int, limit=OUTPUT_LIMIT) -> dict:
    env = dict(environment)
    # Suppress Component Manager resolution/downloads. This cannot constrain arbitrary CMake.
    env["IDF_COMPONENT_MANAGER"] = "0"
    env["PYTHONNOUSERSITE"] = "1"
    env["GIT_TERMINAL_PROMPT"] = "0"
    proc = subprocess.Popen(argv, cwd=str(root), env=env, shell=False,
                            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, start_new_session=os.name == "posix")
    chunks = []
    state = {"bytes": 0, "output_limit_hit": False}

    def consume():
        while True:
            block = proc.stdout.read(4096)
            if not block:
                break
            remaining = limit - state["bytes"]
            chunks.append(block[:max(remaining, 0)])
            state["bytes"] += min(len(block), max(remaining, 0))
            if len(block) > remaining:
                state["output_limit_hit"] = True
                terminate(proc)
                break

    reader = threading.Thread(target=consume, daemon=True)
    reader.start()
    timed_out = False
    try:
        code = proc.wait(timeout=timeout)
    except subprocess.TimeoutExpired:
        timed_out = True
        terminate(proc)
        code = proc.wait(timeout=10)
    except KeyboardInterrupt:
        terminate(proc)
        proc.wait(timeout=10)
        code = 130
    reader.join(timeout=5)
    if proc.stdout:
        proc.stdout.close()
    text = b"".join(chunks).decode("utf-8", errors="replace")
    # Evidence is serialized as data, including any attempted instructions or ANSI controls.
    return {"status": "EXECUTED", "exit_code": 124 if timed_out else 125 if state["output_limit_hit"] else code,
            "timed_out": timed_out, "output_limit_hit": state["output_limit_hit"],
            "trust": "UNTRUSTED_TOOL_OUTPUT", "output": text}


def main() -> int:
    args = parser().parse_args()
    try:
        plan = make_plan(args, ROOT, dict(os.environ))
        if not args.execute:
            if args.action == "doctor":
                plan["status"] = "SDK_METADATA_READY" if not plan["sdk_blocker"] else "BLOCKED"
            emit(plan)
            return 3 if plan["status"] == "BLOCKED" else 0
        if args.action == "menuconfig":
            raise ValueError("Interactive menuconfig is not executed by this bounded runner; use the documented manual procedure")
        timeout = effective_timeout(args)
        emit({"status": "STARTING", "argv": plan["argv"], "hardware": plan["hardware"]})
        result = run_process(plan["argv"], ROOT, dict(os.environ), timeout)
        emit(result)
        return result["exit_code"] if result["exit_code"] >= 0 else 1
    except (OSError, ValueError) as exc:
        emit({"status": "REFUSED", "reason": str(exc)})
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
