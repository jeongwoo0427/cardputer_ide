# Tutorial 10 - The motion sensor (Python)
#
# What you learn
#   - reading a sensor's data registers over I2C, several bytes in one go
#   - putting 16-bit values together from two bytes (little endian, signed)
#   - scaling raw numbers to real units (g, the pull of gravity)
#   - a tiny physics loop: tilt -> acceleration -> speed -> position
#
# The BMI270 (I2C 0x69) measures acceleration on 3 axes; lying flat, gravity shows up
# as about +1 g on Z. cardputer.imu_init() loads the sensor's config file and sets
# +-8 g: 4096 counts per g.
#
# Tilt the Cardputer to roll the ball. Runs for 30 seconds.
#
# Same lesson in C: tutorials/10_motion_c
from machine import I2C
import lcd
import cardputer as cp
import struct
import time

REG_ACC_X_LSB = 0x0C       # X low, X high, Y low, Y high, Z low, Z high
COUNTS_PER_G = 4096

BG = lcd.color565(16, 18, 26)
FG = lcd.color565(230, 230, 230)
BALL = lcd.color565(255, 140, 40)
R = 6

cp.imu_init()
i2c = I2C(0)
lcd.fill(BG)

x, y, vx, vy = 120.0, 70.0, 0.0, 0.0
start = time.ticks_ms()
frame = 0
while time.ticks_diff(time.ticks_ms(), start) < 30000:
    data = i2c.readfrom_mem(cp.IMU_ADDR, REG_ACC_X_LSB, 6)
    # "<hhh": three little-endian signed 16-bit numbers
    ax, ay, az = struct.unpack("<hhh", data)
    gx, gy, gz = ax / COUNTS_PER_G, ay / COUNTS_PER_G, az / COUNTS_PER_G

    # the sensor's X points to the screen's left, its Y down
    vx = (vx - gx * 1.5) * 0.96            # 0.96: a little friction
    vy = (vy + gy * 1.5) * 0.96
    ox, oy = int(x), int(y)
    x += vx
    y += vy
    if x < R or x > 239 - R:               # bounce off the edges
        x = min(max(x, R), 239 - R)
        vx = -vx * 0.5
    if y < 20 + R or y > 134 - R:
        y = min(max(y, 20 + R), 134 - R)
        vy = -vy * 0.5

    lcd.fill_rect(ox - R, oy - R, 2 * R, 2 * R, BG)
    lcd.fill_rect(int(x) - R, int(y) - R, 2 * R, 2 * R, BALL)
    if frame % 10 == 0:
        lcd.text("x %+.2f  y %+.2f  z %+.2f g" % (gx, gy, gz), 4, 2, FG, BG)
    frame += 1
    time.sleep_ms(20)
