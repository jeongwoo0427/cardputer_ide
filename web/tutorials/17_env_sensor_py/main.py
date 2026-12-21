# Tutorial 17 - Weather station: temperature, humidity, air pressure (Python)
#
# What you learn
#   - Grove sensors on I2C: I2C(1) is the Grove port (SDA G2, SCL G1)
#   - finding what's plugged in: i2c.scan() and chip ids
#   - ready-made drivers: the sht3x (SHT30 / SHT40) and bmp280 libraries, added to your app by
#     the IDE - open them (F12) to see the registers and formulas behind each reading
#   - turning pressure into altitude
#
# Plug an M5Stack ENV II, ENV III or ENV IV unit (or any SHT3x / SHT4x / BMP280 board) into
# the Grove port. ENV III's pressure chip (QMP6988) isn't covered; its SHT30 is.
#
# Same lesson in C: tutorials/17_env_sensor_c
from machine import I2C
from sht3x import SHT3x, SHT4x
from bmp280 import BMP280
import cardputer as cp
import lcd
import time

DIM = lcd.color565(128, 128, 128)
HI = lcd.color565(255, 140, 0)

lcd.fill(lcd.BLACK)
lcd.text("Weather station", 4, 4, lcd.WHITE, lcd.BLACK, 1)

i2c = I2C(1)
found = i2c.scan()
print("I2C devices:", [hex(a) for a in found])

sht = None
if 0x44 in found:
    for cls in (SHT3x, SHT4x):           # same address: the one that answers the command wins
        try:
            cls(i2c).measure()
            sht = cls(i2c)
            break
        except OSError:
            pass
bmp = None
for addr in (0x76, 0x77):
    if addr in found:
        try:
            bmp = BMP280(i2c, addr)
            break
        except OSError:
            pass

names = ([type(sht).__name__] if sht else []) + (["BMP280"] if bmp else [])
lcd.text(" ".join(names) if names else "no sensor on the Grove port", 4, 26, DIM, lcd.BLACK)
if not names:
    time.sleep_ms(4000)
    raise SystemExit(1)
lcd.text("Enter ends", 4, 122, DIM, lcd.BLACK)

while True:
    if sht:
        t, rh = sht.measure()
        lcd.text("%5.1f C  %4.1f %%  " % (t, rh), 4, 46, HI, lcd.BLACK, 1)
    if bmp:
        t2, pa = bmp.measure()
        lcd.text("%7.1f hPa  " % (pa / 100), 4, 74, lcd.WHITE, lcd.BLACK, 1)
        lcd.text("~%d m above sea level  " % bmp.altitude(pa), 4, 100, DIM, lcd.BLACK)
        if not sht:
            lcd.text("%5.1f C  " % t2, 4, 46, HI, lcd.BLACK, 1)
    ev = cp.read_key(1000)
    if ev and ev[1] and ev[0] == cp.KEY_ENTER:
        break
