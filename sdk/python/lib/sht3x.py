"""Sensirion SHT3x / SHT4x temperature and humidity sensors (I2C, 0x44).

Found in M5Stack's ENV II / ENV III (SHT30) and ENV IV (SHT40) units: plug them into the
Grove port (I2C(1)).

    from machine import I2C
    from sht3x import SHT3x
    sht = SHT3x(I2C(1))
    temp_c, humidity = sht.measure()
"""
import time

ADDR = 0x44


def _crc(data):
    crc = 0xFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = ((crc << 1) ^ 0x31) & 0xFF if crc & 0x80 else (crc << 1) & 0xFF
    return crc


class SHT3x:
    """An SHT30 / SHT31 / SHT35."""

    _CMD = b"\x24\x00"        # high repeatability, no clock stretching

    def __init__(self, i2c, addr=ADDR):
        self.i2c = i2c
        self.addr = addr

    def _raw(self):
        self.i2c.writeto(self.addr, self._CMD)
        time.sleep_ms(20)
        r = self.i2c.readfrom(self.addr, 6)
        if _crc(r[0:2]) != r[2] or _crc(r[3:5]) != r[5]:
            raise OSError("SHT: checksum error")
        return (r[0] << 8) | r[1], (r[3] << 8) | r[4]

    def _humidity(self, raw):
        return 100 * raw / 65535

    def measure(self):
        """(degrees Celsius, % relative humidity). Takes about 20 ms."""
        t, h = self._raw()
        return -45 + 175 * t / 65535, max(0.0, min(100.0, self._humidity(h)))


class SHT4x(SHT3x):
    """An SHT40 / SHT41 / SHT45."""

    _CMD = b"\xfd"            # high precision

    def _humidity(self, raw):
        return -6 + 125 * raw / 65535
