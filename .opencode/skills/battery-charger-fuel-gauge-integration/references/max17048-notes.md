# MAX17048 integration notes

The proposed Adafruit breakout has address0x36 and logic pull-ups referenced to VIN.
Use3.3V logic with this ESP32. Gauge front/rear grounds are common. Its battery
voltage is measured by the MAX17048 between VDD and GND, so the1S battery-sense
supply and protected grounding topology matter.

Firmware must handle no gauge, too-low battery, bus failure and stale readings.
Displayed state is UNKNOWN on missing evidence, not0% or100% by default.
Do not confuse battery voltage/percentage with charger status or proof of safe
charge termination. Confirm actual part/revision and use the correct data format.

Primary sources:
- https://learn.adafruit.com/adafruit-max17048-lipoly-liion-fuel-gauge-and-battery-monitor/pinouts
- https://www.analog.com/media/en/technical-documentation/data-sheets/max17048-max17049.pdf

These are references to consult deliberately, not network downloads made by scripts.
