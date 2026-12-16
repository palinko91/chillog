# WF24 formatting progress patch

Base: 6d17e0e88f8e0b674754b78574d3f72b0f8275a7.
Status: host-verified patch; ESP-IDF target build and physical acceptance pending.

Outcome: preserve the existing Format-left / Cancel-right confirmation;
after confirmation or a website-origin job, show an exclusive themed status
view with actual phase, indeterminate activity, monotonic elapsed time,
success/error and Done. Temporary display-awake ownership does not write
Always On or unlock a pre-existing lock. Done restores a fresh timeout;
a previously locked screen stays locked.

Worker filesystem work finishes before a small completion mailbox is
consumed by app_format_poll_ui under the existing UI lock. That commit
filters now-deleted SD identities from the cached catalog (internal entries
are unchanged), applies verified capacity and only then publishes DONE.
Replay notifications cannot re-execute the same job. Normal periodic
fullness work keeps its cached value while format ownership is active.

Host evidence: real controller with mocked formatter/media, production
inactivity functions with virtual time, real LVGL 9.6 RGB565 renders in both
themes, pointer shielding, phase/result/fast-job handling, 60 repeated job
cycles without object/style growth, and actual EEZ cached-catalog filtering.
ASan/UBSan used for LVGL/catalog tests; LeakSanitizer disabled because this
execution host reports ptrace incompatibility. No real card was formatted.

Same-agent source/diff review, not independent review. SDK/toolchain,
display buffering, partitions, generated EEZ, website, CSV, Wi-Fi/clock,
recording pipeline, allocator/observer and the 4608-byte timer stack are
unchanged. Original TLSF writer remains UNKNOWN. Target stack/memory and
physical behavior must not be claimed from host tests.
