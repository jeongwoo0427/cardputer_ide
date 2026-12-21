"""Bosch BMP280 air pressure and temperature sensor (I2C, 0x76 or 0x77).

Found in M5Stack's ENV II and ENV IV units (with an SHT humidity sensor, see sht3x) and BMP280
boards; plug them into the Grove port (I2C(1)).

    from machine import I2C
    from bmp280 import BMP280
    bmp = BMP280(I2C(1))
    temp_c, pa = bmp.measure()           # pa / 100 = hPa
    print(bmp.altitude(pa))              # metres
"""
import struct

ADDR = 0x76
ADDR_ALT = 0x77


class BMP280:
    """Starts continuous measurement (temperature x2, pressure x16 oversampling, IIR filter 16)."""

    def __init__(self, i2c, addr=ADDR):
        self.i2c = i2c
        self.addr = addr
        if i2c.readfrom_mem(addr, 0xD0, 1)[0] != 0x58:
            raise OSError("no BMP280 at 0x%02x" % addr)
        (self.t1, self.t2, self.t3, self.p1, self.p2, self.p3, self.p4, self.p5, self.p6, self.p7,
         self.p8, self.p9) = struct.unpack("<HhhHhhhhhhhh", i2c.readfrom_mem(addr, 0x88, 24))
        i2c.writeto_mem(addr, 0xF5, b"\x10")   # standby 0.5 ms, filter x16
        i2c.writeto_mem(addr, 0xF4, b"\x57")   # osrs_t x2, osrs_p x16, normal mode

    def measure(self):
        """(degrees Celsius, pascals). Compensation from the BMP280 datasheet, section 8.1."""
        r = self.i2c.readfrom_mem(self.addr, 0xF7, 6)
        adc_p = (r[0] << 12) | (r[1] << 4) | (r[2] >> 4)
        adc_t = (r[3] << 12) | (r[4] << 4) | (r[5] >> 4)
        v1 = (adc_t / 16384 - self.t1 / 1024) * self.t2
        v2 = (adc_t / 131072 - self.t1 / 8192) ** 2 * self.t3
        t_fine = v1 + v2
        v1 = t_fine / 2 - 64000
        v2 = v1 * v1 * self.p6 / 32768
        v2 = v2 + v1 * self.p5 * 2
        v2 = v2 / 4 + self.p4 * 65536
        v1 = (self.p3 * v1 * v1 / 524288 + self.p2 * v1) / 524288
        v1 = (1 + v1 / 32768) * self.p1
        if v1 == 0:
            return t_fine / 5120, 0.0
        p = 1048576 - adc_p
        p = (p - v2 / 4096) * 6250 / v1
        v1 = self.p9 * p * p / 2147483648
        v2 = p * self.p8 / 32768
        return t_fine / 5120, p + (v1 + v2 + self.p7) / 16

    @staticmethod
    def altitude(pressure_pa, sea_level_pa=101325):
        """Height in metres from the pressure, against the sea-level pressure (101325 Pa
        standard; your local weather report's value is more accurate)."""
        return 44330 * (1 - (pressure_pa / sea_level_pa) ** 0.1903)
