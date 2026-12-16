# RTOS and memory checks

Trace which task owns each FILE pointer, buffer, widget, I2C transaction and
network state. Define synchronization for start/stop/delete and worker callbacks.
Do not rely on a volatile flag as complete cross-task ownership protection.

Check callbacks for blocking I/O and for execution context. LVGL changes use the
existing esp_lvgl_port lock/owner path; timer callbacks must remain short.
Do not hold the UI lock across sensor delays, CSV reads or network operations.
Use bounded queues/timeouts and preserve watchdog progress.

Measure stack watermark, free internal heap/PSRAM, allocations and task timing
when those resources are the suspected bottleneck. Choose the smallest useful
instrumentation; do not add a generic diagnostics framework automatically.
Verify DMA capability/alignment/cache behavior against the actual driver.

Test stop/restart, repeated initialization, partial failures and clean resource
release. Label host mocks separately from real scheduling/driver behavior.
