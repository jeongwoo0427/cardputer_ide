# Tutorial 02 - A button on a GPIO pin (Python)
#
# What you learn
#   - machine.Pin: a GPIO pin as an input with a pull-up resistor
#   - reading it with pin.value()
#   - telling "just pressed" from "still held" (edge detection)
#   - ignoring contact bounce (debouncing)
#
# Wiring: on the 14-pin header on top of the Cardputer, connect G4 to a GND pin with a
# jumper wire - touching them together counts as a press - or put a push button between
# them. The chip's own pull-up resistor holds G4 at 1 while nothing is connected; the
# wire pulls it to ground: 0.
#
# Connect and release G4 a few times. The app ends after 5 presses or 20 seconds.
# (The G0 button on the side does not work as an input here: G0 or Esc stop any app.)
#
# Same lesson in C: tutorials/02_button_c

from machine import Pin
import time

button = Pin(4, Pin.IN, Pin.PULL_UP)     # G4 on the top header; reads 1 when not pressed

print("connect G4 to GND (5 presses or 20 s)")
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
