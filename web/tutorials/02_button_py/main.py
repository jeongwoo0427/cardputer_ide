# Tutorial 02 - The G0 button (Python)
#
# What you learn
#   - machine.Pin: a GPIO pin as an input with a pull-up resistor
#   - reading it with pin.value()
#   - telling "just pressed" from "still held" (edge detection)
#   - ignoring contact bounce (debouncing)
#
# The G0 button is the small button on the side, on GPIO0. When nobody presses it,
# the pull-up resistor holds the pin at 1; pressing connects it to ground: 0.
#
# Press G0 a few times. The app ends after 5 presses or 20 seconds.
# (Holding G0 for one second stops any app: press it briefly here.)
#
# Same lesson in C: tutorials/02_button_c

from machine import Pin
import time

button = Pin(0, Pin.IN, Pin.PULL_UP)     # reads 1 when not pressed

print("press G0 (5 presses or 20 s)")
last = 1                                 # the level at the previous check
presses = 0
last_change = 0
start = time.ticks_ms()

while presses < 5 and time.ticks_diff(time.ticks_ms(), start) < 20000:
    now = button.value()
    t = time.ticks_ms()
    # A mechanical contact "bounces" for a few milliseconds: changes closer than
    # 30 ms to the previous one are ignored.
    if now != last and time.ticks_diff(t, last_change) > 30:
        last_change = t
        if now == 0:                     # 1 -> 0: just pressed
            presses += 1
            print("pressed", presses)
        else:                            # 0 -> 1: let go
            print("released")
        last = now
    # Checking every 5 ms is "polling". Tutorial 06 waits for keys instead.
    time.sleep_ms(5)

print(presses, "presses, bye")
