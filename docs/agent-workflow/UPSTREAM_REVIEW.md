# Upstream review and hardening

Review date: 2026-10-25. Exact repository commits and source blob/hash records are
in sources.lock.json. Remote source was read as data; upstream scripts/installers
were not executed. The package contains project-specific rewritten/adapted skills.

## Requested findings

| Finding | Observed source / treatment |
| --- | --- |
| External hardcoded validator | Confirmed in firmware skill validate.sh. Replaced by a repository-relative launcher and bundled standard-library validator. No dependency on another user's home directory. |
| pip install PyYAML | Confirmed in validate.sh. Removed; distributed validation uses only Python standard library. No venv/bootstrap install step. |
| Remote ADF compatibility README fetch | Confirmed in check_plugin_compatibility.py. Original checker omitted. Replacement compares bounded local declarations to an explicit JSON baseline and never fetches a matrix. A match is not a compatibility certification. |
| Untrusted serial/source/config instructions | Added authority/data boundaries in AGENTS, every relevant skill and SECURITY.md. Output is JSON-escaped data. No claim of complete prompt-injection immunity. |
| Arbitrary shell arguments | Replaced upstream shell wrappers with fixed-action shims and closed argparse options. No pass-through IDF args, shell=True, eval, auto source/profile changes or port autodetection. |
| Powerful SDK/Git capabilities | Not inherently vulnerabilities when deliberately used. The new runner is dry-run by default, selects a trusted SDK explicitly and separates build, hardware and storage overwrite. It runs no Git commands. OpenCode shell operations otherwise ask. |
| Automatic target changes and hidden operations | No set-target, combined flash/monitor, erase, eFuse, flash-encryption or automatic fullclean operation. |
| Full flash overwrites Chillog data | Runner defaults to app-flash; full flash requires explicit acknowledgement and prior authorization/backup. Runtime formatting remains a separate risk. |

## Source selection and changes

### adamlipecz/esp32-firmware-engineer-skill

Reviewed commit 2d5737faed742c09dfe89197871b635e7608376b.
No repository LICENSE file was found at this revision. No upstream scripts,
C templates, reference text or agent metadata are redistributed.
The replacement SKILL.md/references and central runner are newly authored for
Chillog. The upstream name/concepts and requested security findings are credited.

Removed incidental service-terminal creation, forced remote ADF/SR evidence,
shell-profile modification, arbitrary IDF arguments and broad stop/ask rules.
Unknown hardware blocks only the dependent physical work. The codebase's known
ESP32-S3/LVGL/EEZ baseline is reused.

### easyzoom/aix-skills

Reviewed commit bb4c9bf475be49885425e7d48dc4db03b6e93d8b, MIT.
Adapted selected debug/log, sensor, LVGL and battery/gauge guidance.
Its catalogue/install/release/CI scripts and unrelated skills are not installed.
The upstream battery verification suggestion to overheat a pack/unplug an NTC
is expressly excluded. MAX17048 notes are separated from BQ charger/gauge
register sequences and learning/profile behavior.
LVGL v8 completion examples are not used as v9 API instructions.

### marcusjhang/lvgl-ui

Reviewed commit 95a28e87e84d6a54d916be5f11fa8b9b15a2e5b7, MIT.
Adapted tokens, hierarchy, reusable state styling and layout verification.
No upstream C template is automatically compiled/installed. Removed assumptions
about AMOLED power savings, arbitrary20px click expansion, portrait/game layout
and a mandated theme. Added EEZ source/generated-output consistency and actual
480x272 TFT constraints.

### Datory and Borderlink

Datory commit 82ff0ed2476c814a07d82ad0352f797efc8daa3d.
Borderlink commit b54b67f0c1acff71539e7f7dd6aa05b9c560d07d.
Adapted workflow concepts only. No credentials, application source, production
configuration or service infrastructure is included.

## OpenCode compatibility

The project config uses the documented v1 JSON/Markdown format, also represented
by the official config-v1.json schema. The current upstream config migration
maps v1 bash->shell and task->subagent for v2 normalization.
Actual installed OpenCode loading/merged permissions were NOT exercised here;
record and inspect them locally before relying on them. Do not silently remove
restrictive fields to work around an older/incompatible client.

Official references:
- https://opencode.ai/docs/config/
- https://opencode.ai/docs/agents/
- https://opencode.ai/docs/permissions/
- https://opencode.ai/docs/skills/
- https://opencode.ai/docs/commands/
- https://github.com/anomalyco/opencode

## Limits

No third-party suite received a blanket security certification.
The checks enforce specific structure/input/operation constraints, not model
alignment or OS isolation. Trusting a checkout/SDK is still a real execution
decision. Network-block the build environment when strict offline behavior is
required. Physical electrical safety and real toolchain builds remain separate.
