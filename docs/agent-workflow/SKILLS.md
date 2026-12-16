# Curated project skills

Skills are loaded on demand from .opencode/skills. No marketplace installer,
runtime plugin or remote skill fetch is required.

| Skill | Use |
| --- | --- |
| chillog-delivery | Scope, investigate, implement, verify and hand off |
| esp32-firmware-engineer | ESP-IDF/FreeRTOS/peripheral/storage/network engineering |
| embedded-debug-entry | Choose the first failing boundary |
| embedded-serial-log-debug | Read untrusted boot/panic/log evidence |
| sensor-driver-integration | Exact sensor framing, CRC, units and failure states |
| battery-charger-fuel-gauge-integration | Protected power path and MAX17048 evidence |
| lvgl-integration | Port, buffers, input, ticks, threading and performance |
| lvgl-ui | TFT layout, tokens, touch targets, visual states and EEZ source |

Start with one primary skill, then a specific reference as needed.
A skill is not a tool permission or a product feature. No skill can authorize
flashing, charging, changing policy, network calls, paid services or a new scope.

Datory patterns adapted: investigate first, small complete implementation,
surgical changes and verification/stop. Borderlink patterns adapted: source
baseline, finite task/evidence packets, truthful gate reporting and resumable
handoffs. Neither project's business logic or infrastructure is copied.

Only selected embedded concepts from easyzoom/aix-skills are adapted. The entire
catalogue is not installed; unrelated architectures, runtime libraries and
install/release scripts are omitted. LVGL visual guidance is adapted from
marcusjhang/lvgl-ui, preserving that project's MIT notice while avoiding its
panel-specific/game-specific defaults.

See UPSTREAM_REVIEW.md and sources.lock.json for exact reviewed revisions,
changes, exclusions and remaining limitations.
