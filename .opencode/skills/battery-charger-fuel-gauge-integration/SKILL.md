---
name: battery-charger-fuel-gauge-integration
description: "Review Chillog battery-pack topology, charger/boost/protection grounds, USB power paths and MAX17048 firmware integration using exact parts and measurements; use before any battery bring-up decision."
---

# Battery and gauge integration

Read docs/hardware/POWER_REVIEW.md. The current wiring proposal is NOT APPROVED.
Separate software work from electrical validation. Unknown exact charger,
protection path or cell wiring blocks energization, not unrelated firmware review.

Establish actual cell chemistry/topology, charger/boost/protection models and
revisions, charge/current settings, fuse/wire/switch ratings, USB-C input,
simultaneous-power intentions and measured load. Never infer those from a
generic module photo, pin label, battery count or a gauge percentage.

Trace raw-cell B+/B- separately from protected-pack/system nodes. A gauge,
USB lead, scope or measurement ground must not bypass a protection switch.
For MAX17048 distinguish VIN logic pull-ups from Bat/VDD sensing; retain
VDD-to-Bat for1S sensing. Never connect a series pack or boosted5V as a
single-cell battery-sense source. INT is an alert, not a protection cutoff.

Use its actual datasheet/library/register contract, not BQ charger commands.
Do not copy BQ27441 unseal/profile/learning instructions to MAX17048.
Do not issue QuickStart repeatedly or under arbitrary load; investigate voltage
and model/temperature assumptions first. Do not claim precision from default
SOC alone, and do not derive remaining hours without a measured load model.

Read-only sensing software may be developed with explicit unavailable/stale
states and a mock transport. Physical gauge/battery approval needs separate
evidence. No deliberate overheating, shorts, NTC removal on an energized pack,
protection bypass or unattended charge-cycle automation is an agent test.

Use a reviewed bench procedure and suitable protected hardware for subsequent
measurements. Report exactly what is observed vs inferred and what remains unknown.
