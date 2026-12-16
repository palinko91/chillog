---
name: chillog-delivery
description: "Plan, implement and finish a bounded Chillog change with minimal context, one owner, focused proof and a resumable handoff; use for normal OpenCode work and verification."
---

# Deliver a Chillog change

Read AGENTS.md and CURRENT_STATE.md. Define the requested observable outcome,
non-goals, owning paths and smallest sufficient proof. For nontrivial work
create a short task/evidence packet from the project templates.

For an ambiguous failure, separate observed symptoms from inferred causes.
Trace the actual input/state/ownership boundary and falsify the cheapest credible
mechanism before editing. Do not collect every file or launch a swarm.

Implement the smallest complete outcome using the existing architecture.
Avoid incidental frameworks, dependencies, config modes or cleanups.
Preserve user changes, stored logs, EEZ source bindings and error/recovery behavior.

Run focused checks, fix material failures and review the actual diff. Broaden
tests only when changed interfaces, a new concern or release scope requires it.
Reuse still-current evidence. PASS, FAIL, BLOCKED and NOT_RUN are distinct.
A missing SDK, actual serial connection or CAD model is not a passing gate.

Default to a same-agent review and label it honestly. An independent review
requires a separate explicitly requested reviewer invocation, bounded scope and
evidence. Do not claim independence merely because this skill was loaded twice.

Save the exact checkout state, checks/exits, proof limits, unresolved blockers
and next action in CURRENT_STATE.md. Stop when acceptance is met.
Do not use the end of a task to add unrelated polish or repeatedly rerun a green suite.
