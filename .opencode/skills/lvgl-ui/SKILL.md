---
name: lvgl-ui
description: "Design or improve Chillog LVGL9.6 touchscreen layouts, hierarchy, themes, buttons and visual states on the 480x272 TFT while preserving EEZ Studio source and existing behavior."
---

# Chillog LVGL visual design

Use this for visual layout/state design; use lvgl-integration for porting,
tearing, touch or memory problems. Follow the requested product scope and the
existing EEZ workflow. Do not impose an unrelated companion/game aesthetic.

Inspect current screens, bindings and the exact 480x272 canvas first.
Keep the main readings and logging state legible. Use one clear reading order,
consistent spacing, named theme roles and a small type scale. Prefer compact
controls with adequate touch targets over tall decorative buttons.

The screen is backlit TFT, not AMOLED. A dark theme does not turn off pixels'
backlight or prove battery savings. Preserve the current theme unless a redesign
is requested; compare styles using actual screenshots rather than claiming
one theme is universally correct.

Read [design rules](references/design-rules.md) for tokens and states, and
[EEZ workflow](references/eez-workflow.md) before editing generated UI output.

Use the existing icon/font system. New artwork or fonts need explicit scope,
license, flash/RAM budget and tooling already available. No asset downloads,
package installs, shell snippets or new simulator dependencies are automatic.

Check pressed, disabled, active, error, loading and disconnected states.
Long strings, numeric extremes, unit changes and touch hit areas must fit.
Do not enlarge click areas so far that adjacent controls overlap.
Preserve clear confirmation for destructive log deletion.

Implement the authorized slice, compile with the current LVGL version, inspect
rendered output when a renderer exists, and state physical-touch checks still
pending. A mockup alone is not a validated EEZ/LVGL screen.
