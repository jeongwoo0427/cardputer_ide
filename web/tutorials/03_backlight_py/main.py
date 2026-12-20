# Tutorial 03 - Backlight brightness with PWM (Python)
#
# What you learn
#   - PWM (pulse width modulation): switching a pin on and off very fast, where the
#     share of "on" time (the duty) sets how bright an LED looks
#   - machine.PWM: frequency + duty_u16 (0 = always off, 65535 = always on)
#
# The screen's backlight is on GPIO38. While this app runs it drives the pin; the
# firmware takes it back when the app ends. The backlight driver chip only dims
# well at low PWM frequencies, so this uses 256 Hz.
#
# Watch the screen fade out and back in three times.
#
# Same lesson in C: tutorials/03_backlight_c (ESP-IDF's LEDC driver, which PWM uses)

from machine import Pin, PWM
import time

backlight = PWM(Pin(38), freq=256, duty_u16=65535)

for n in range(1, 4):
    print("fade", n, "of 3")
    # Eyes see brightness roughly on a log scale: a duty that grows with the square
    # of the step looks like an even fade.
    for step in range(32, -1, -1):
        backlight.duty_u16(step * step * 65535 // (32 * 32))
        time.sleep_ms(25)
    for step in range(0, 33):
        backlight.duty_u16(step * step * 65535 // (32 * 32))
        time.sleep_ms(25)

backlight.deinit()
print("done: the firmware takes the backlight back")
