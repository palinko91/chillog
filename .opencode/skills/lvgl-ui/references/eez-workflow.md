# EEZ source and generated output

The source project is eez_project/Chillog.eez-project (LVGL9.6,480x272).
Generated screens/assets live in main/ui. Custom behavior also lives there:
actions.cpp and vars.c must not be deleted or blindly regenerated.

For layout changes, update the EEZ source and regenerate the corresponding
files using the user's existing trusted EEZ version/tooling. Review the diff:
unexpected global-variable/action reordering can break generated bindings.
Inspect ui.c, screens.c/.h, variables, actions and assets as a coherent set.

If EEZ is unavailable, prepare a source-level change or mockup with a clearly
pending generation gate. Do not claim synchronized generated output.
Do not silently switch to hand-maintained screen code or a different UI designer.
A deliberate emergency generated-code patch needs a documented source-sync
follow-up in the same task; it is not the default workflow.

Keep unrelated generated assets and vendored LVGL untouched. Any C helper
template must be adapted to the project's style ownership/lifetime and compiled;
no untested upstream C snippet is installed by this skill.
