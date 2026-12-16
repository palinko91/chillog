# Battery proposal: NOT APPROVED

This records open findings from the user's wiring image. It is not a construction
schematic or approval to energize a battery pack.

## Known corrections and unresolved questions

1. Proposed MAX17048 SCL/SDA were routed to GPIO9/8, which drive the LCD.
   A future integration should use the existing SCL20/SDA19 bus after review.
2. MAX17048 front/rear GND pads are common. Connecting one to system OUT-
   and one to raw battery B- can bypass a low-side protection switch.
   Identify the exact charger/protection topology before assigning gauge grounds.
3. For MAX17048 retain VDD-to-Bat; its voltage ADC measures VDD vs GND.
   Do not bridge Vin and Bat or power VDD from regulated3.3V for battery sensing.
4. The user states the planned pack is 1S3P (three cells in parallel). Recorded
   as user-stated intent only: no pack has been assembled, measured, or approved
   here. MAX17048 is a 1S voltage gauge; a 1S3P pack is still 1S electrically,
   but protection, balancing practice, wiring, and charge limits still need the
   evidence listed below before any electrical work.
5. Charger/boost model, cell chemistry/model, charge settings, protection limits,
   current capability, USB-C CC configuration and input/output isolation are unknown.
6. Fitted sensor is SHT45 per user clarification (an SHT3x marking appears in a
   board photo, treated as other stock). The firmware SHT45 driver stands; the
   WF02 integrity work still applies (CRC validation, invalid-sample policy).
7. A gauge percentage or alert is not an overcharge/undervoltage/current cutoff.
8. Confirm fuse, insulation, strain relief, connector polarity and acceptable
   temperature range in the eventual physical design. Never test by heating
   or shorting a real lithium pack.

## Evidence needed before an electrical decision

Exact module product links/schematics and revisions; cell pack specification and
wiring; protection circuit; USB-C socket pinout and CC resistors; measured loads
at full brightness/Wi-Fi; intended simultaneous charging/operation/USB connection;
switch and wire ratings; verified pin/voltage measurements using suitable equipment.

Use a properly assembled protected pack and appropriate professional review
where necessary. A software workflow cannot establish physical safety.

## Firmware status (software only)

The firmware now includes a read-only MAX17048 monitor (`main/max17048.c`):
shared-bus (SCL20/SDA19) polls of VERSION/VCELL/SOC every 10 s in its own
task, an explicit validity snapshot, EEZ battery-percentage publishing on
valid polls only, TFT `n/a` while invalid/absent, and `/api/health`
battery fields (nulls while unavailable). No register writes, quick-start,
calibration, or configuration exist in the driver.

This changes nothing above: **the battery proposal remains NOT APPROVED**.
The monitor assumes a correctly wired 1S gauge (VDD-to-Bat sensing, no
protection bypass through common GND pads); whether any physical unit is
wired that way is unverified, and charger/protection/topology/USB
isolation evidence is still missing. SOC is a model estimate, not a
cutoff. Software presence must not be read as physical approval.

## Primary references

- https://learn.adafruit.com/adafruit-max17048-lipoly-liion-fuel-gauge-and-battery-monitor/pinouts
- https://github.com/adafruit/Adafruit-MAX17048-PCB
- https://www.analog.com/media/en/technical-documentation/data-sheets/max17048-max17049.pdf
- https://github.com/VIEWESMART/UEDX48270043E-ESP32-4.3inch-Touch-Display
- https://sensirion.com/media/documents/213E6A3B/63A5A569/Datasheet_SHT3x_DIS.pdf
