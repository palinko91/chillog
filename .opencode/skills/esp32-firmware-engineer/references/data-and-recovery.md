# Measurement and stored-data integrity

Confirm sensor model, address, command length, conversion delay, byte order,
CRC bytes, physical units and conversion formula from its actual datasheet.
An ACK does not establish identity. Preserve the last valid reading separately
from validity/staleness; do not silently write zero when a read fails.

Use monotonic time for intervals and well-defined wall time for timestamps.
Handle unset RTC, timezone/DST, browser/network time changes and a running session
without inventing an ordering guarantee. Preserve the existing CSV contract
unless the task changes readers and writers together.

Check repeated sessions on the same date, unique filenames, failed open/write/
flush/close/rename, full storage and restart after interrupted writes.
No truncation, erase or mount-triggered format may be an invisible recovery step.
Use disposable fixtures first; real logs need an export/verified backup.

The current code flushes each recorded row and shares logging/chart state.
Those are observations, not proof of power-loss durability or concurrency safety.
