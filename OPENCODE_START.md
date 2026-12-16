# Start Chillog development with OpenCode

This is an overlay for palinko91/chillog, reviewed at
84517c8fe8badaa43b3edf79c9e6aa8f4fecd824. It changes development guidance only.
No firmware, wiring, CAD model, credentials, global configuration or CI job is included.

## Install the overlay

1. Extract the ZIP into a temporary folder first. Read AGENTS.md and
   docs/agent-workflow/SECURITY.md.
2. Copy its contents into the ROOT of your local Chillog Git checkout.
   Include the hidden .opencode directory. Do not place the whole extracted folder
   one level below Chillog.
3. If AGENTS.md, opencode.json or any supplied path already exists, merge it;
   do not overwrite existing project instructions/configuration blindly.
4. Open the trusted ESP-IDF terminal/PowerShell environment you already use.
   This pack never installs or activates the SDK for you.
5. From the project root, run:

       python scripts/chillog/validate.py
       python -m unittest discover -s tests/agent_workflow -p "test_*.py"
       python scripts/chillog/compatibility.py
       python scripts/chillog/idf_tool.py doctor

   Use python3 instead of python on systems where that is the installed command.
   Python 3.10+ is required; the distributed checks use only its standard library.
   Doctor may report BLOCKED if the SDK environment is not open. This is truthful,
   not a reason to install packages automatically.

## Start OpenCode

Run opencode --version and record the installed version in the first handoff.
Launch opencode from the Chillog root, keeping your existing paid/Go model selection.
Do NOT use --auto or enable auto-approval. This pack does not set provider/model IDs.
Select the chillog primary agent if it is not already selected.
Confirm the /chillog-start command and project skills are visible.

Run:

    /chillog-start

The first session should inspect the overlay, report local baseline/toolchain
availability and wait for your first firmware/UI request. It should not redesign
the UI, alter pins, flash, start charging, or enable the FreeCAD bridge.

Suggested first message:

> Read AGENTS.md and CURRENT_STATE.md. Verify the workflow installation and the
> current local checkout. Use my selected model, keep work local, and report
> readiness plus exact blockers. Do not modify firmware or operate hardware yet.

## Everyday commands

| Command | Purpose |
| --- | --- |
| /chillog-start | Resume from current facts and inspect readiness |
| /chillog-plan <request> | Inspect and prepare a bounded task packet |
| /chillog-work <request> | Implement the requested local slice and verify it |
| /chillog-check | Run focused offline checks and report unavailable gates |
| /chillog-review <paths/task> | Explicitly request one read-only review subagent |
| /chillog-handoff | Save result, remaining gates and next action |

Review is optional and consumes another model turn/context. There is no automatic
multi-agent fan-out. Routine local work should not repeatedly ask permission,
but the supplied security profile asks before shell execution beyond its two
offline checker commands. Prefer approving a specific reviewed command once
rather than allowing all Python/Bash commands for the session.

## Build and flash separately

Plan a build without running SDK code:

    python scripts/chillog/idf_tool.py build

After the task authorizes a local build and the project/SDK code is reviewed:

    python scripts/chillog/idf_tool.py build --execute --trust-project-code

A build may fail with missing managed dependencies. Provision them separately
from trusted pinned sources; never turn a missing dependency into an automatic
pip/npm/git/curl download inside the checks. The runner disables IDF Component
Manager for its child, but CMake itself is not an offline sandbox.

After authorization for this exact device/port, application-only flash on Windows:

    python scripts/chillog/idf_tool.py flash --port COM7 --execute --trust-project-code --allow-hardware

Replace COM7 with your actual port; do not guess it. Linux example: /dev/ttyUSB0.
This selects app-flash, preserving SPIFFS at the flashing stage. New firmware
can still alter storage at runtime; inspect that behavior and back up logs first.
Partition/bootloader changes need a separately reviewed full-flash plan.

A full flash additionally requires --full-flash --ack-storage-overwrite.
The flag is not a substitute for authorization and a verified backup.

## Menuconfig and serial monitoring

The runner only PLANS menuconfig. If configuration changes are authorized,
run the displayed argv manually in an interactive trusted SDK terminal, then
review sdkconfig/sdkconfig.defaults and regenerate documented evidence.
No automatic set-target or fullclean is provided.

Monitoring requires the exact port, --execute --trust-project-code and
--allow-hardware. It is a bounded noninteractive diagnostic attempt (at most
30 seconds), may fail if a TTY is required, and may reset the device.
An interactive idf.py monitor session is a separately authorized manual action.
Do not treat capture timeout as a passing on-device gate.

## Configuration checks

This uses documented OpenCode JSON/Markdown conventions. The exact installed
OpenCode binary could not be exercised when the pack was prepared.
Before relying on permissions, inspect your effective local configuration:
global, custom, managed and inline config can add plugins/MCP/tools or overrides.
Do not paste full config/auth files into chat. Confirm only the intended tools
and the chillog/chillog-review permissions are active. If the installed version
rejects a key, preserve the restrictive intent and report the exact error rather
than deleting the permissions block.

Do not run /init over AGENTS.md or auto-install an upstream skill marketplace.
No package.json, npm hooks, CI workflow or auto-enabled MCP is shipped.
For FreeCAD, see docs/agent-workflow/freecad-mcp.example.json; it is disabled
and must be merged/reviewed separately when housing work is actually requested.
