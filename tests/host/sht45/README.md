# SHT45 host tests

Exercises the **production** `main/sht45.c` on the host with a scripted I2C
stub (`stubs/`, `test_sht45.c` backend) for the ESP-IDF 6.x I2C master API
(`driver/i2c_master.h`, shared bus via `main/app_i2c.h`). Covers: nominal
valid frame, each CRC failing independently, transport failure in both
phases, humidity clamp high/low, NULL arguments, init probe ok/fail, and
recovery after a failure.

Run: `sh run.sh` (needs only host `gcc`; exit 0 = all pass).

Vectors: Sensirion SHT4x CRC-8 (poly 0x31, init 0xFF) with frame checksums
generated offline; corroborated by two Sensirion-published examples
(`0xBEEF -> 0x92`, `0x0000 -> 0x81`). Conversions per the SHT4x datasheet
(`T = -45 + 175*ticks/65535`, `RH = clamp(-6 + 125*ticks/65535, 0, 100)`),
matching Sensirion's official SHT4x driver.
