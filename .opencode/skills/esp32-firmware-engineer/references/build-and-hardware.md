# Build, flash and hardware are separate gates

The offline compatibility checker compares local declarations with a recorded
baseline. It does not establish an official cross-framework support matrix.
Do not fetch ESP-ADF/SR data for a project that does not use those stacks.

The runner takes its project root from its own location and its SDK from the
explicit IDF_PATH. It does not source export.sh or shell profiles. A missing
toolchain/dependency is BLOCKED; provisioning is separate, trusted and pinned.

Build is a fixed command with list argv and shell=False. CMake and SDK execution
remain powerful and require trusted code/environment. Use no network at the host
level when strict offline execution is required.

Plan before hardware access. Select the exact port, board and candidate.
The runner defaults to application-only flashing (app-flash). Ordinary project
flashing omits the SPIFFS image (still generated at build); explicit
storage-flash provisions storage and needs authorization, a backup and explicit
overwrite acknowledgement. Bootloader/partition changes need separate review.
Execution and acknowledgment controls are unchanged.
Even app-flash can run new firmware that formats storage; review boot behavior.

Monitoring may reset a device, interrupt a recording or need an interactive TTY.
Never auto attach or auto follow flash with monitoring. The bounded runner's
timeout is a failed/incomplete diagnostic, not proof of healthy firmware.
