# Tutorial 14 - RGB LED strips: WS2812 / NeoPixel (Python)
#
# What you learn
#   - addressable LEDs: each LED has its own red, green and blue, set over one data wire
#   - MicroPython's neopixel module: np[i] = (r, g, b) in a buffer, np.write() sends it
#   - colour wheels and animation timing
#
# Wiring: the strip's DIN to G2, 5V to 5V, GND to GND (the Grove port has all three; an
# M5Stack RGB LED unit plugs straight in). If your unit carries the data on the other
# Grove wire, set PIN to 1. Each LED draws up to 60 mA at full white: on USB power keep
# strips short or dim (this lesson uses 1/8 brightness).
#
# Keys: Up / Down change the speed, Enter ends.
#
# Same lesson in C: tutorials/14_led_strip_c
from machine import Pin
from neopixel import NeoPixel
import cardputer as cp
import lcd

PIN = 2
LEDS = 8
BRIGHTNESS = 32          # 0-255


def wheel(pos):
    """A hue 0-255 around the colour wheel -> (r, g, b)."""
    pos &= 255
    if pos < 85:
        return 255 - pos * 3, pos * 3, 0
    if pos < 170:
        pos -= 85
        return 0, 255 - pos * 3, pos * 3
    pos -= 170
    return pos * 3, 0, 255 - pos * 3


lcd.fill(lcd.BLACK)
lcd.text("LED strip on G2", 4, 4, lcd.WHITE, lcd.BLACK, 1)
lcd.text("Up / Down: speed, Enter: end", 4, 40, lcd.WHITE, lcd.BLACK)

np = NeoPixel(Pin(PIN), LEDS)
speed = 4
offset = 0
while True:
    for i in range(LEDS):
        r, g, b = wheel(offset + i * 256 // LEDS)
        np[i] = (r * BRIGHTNESS // 255, g * BRIGHTNESS // 255, b * BRIGHTNESS // 255)
    np.write()
    offset += speed

    lcd.text("speed %2d  " % speed, 4, 70, lcd.WHITE, lcd.BLACK, 1)

    ev = cp.read_key(30)             # also the frame delay
    if ev and ev[1]:
        key = ev[0]
        if key == cp.KEY_ENTER:
            break
        if key == cp.KEY_UP and speed < 32:
            speed += 1
        elif key == cp.KEY_DOWN and speed > 0:
            speed -= 1

np.fill((0, 0, 0))                   # all off
np.write()
