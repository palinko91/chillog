# SHT identity and compatibility

Current repository observation: main/sht45.c sends one-byte0xFD and reads6 bytes.
The pictured SHT3x module cannot be assumed to support that command.
Use its exact digital variant's command/response specification.

For any sensor, verify CRC and humidity/temperature conversion coefficients
against its own datasheet. Add discriminating regressions with independent
expected values; a test copying the implementation formula is not proof.

Primary SHT3x source:
https://sensirion.com/media/documents/213E6A3B/63A5A569/Datasheet_SHT3x_DIS.pdf
Consult the actual SHT4x datasheet deliberately when the physical part is confirmed.
