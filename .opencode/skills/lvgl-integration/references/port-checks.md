# Port proof record

Record LVGL version, geometry, color format/byte order, framebuffer locations
and sizes, draw mode, completion owner, tick/handler schedule, I2C mapping and
input transform. Name the actual owning files and SDK/port versions.

Measure frame time, internal heap/PSRAM, stack watermark and missed deadlines
only when relevant. Distinguish source settings, simulator observations and
physical oscilloscope/logic-analyzer results. Check rendering and touch together
after a rotation or coordinate-transform change.
