# Tutorial 01 - Hello, Cardputer (Python)
#
# What you learn
#   - a Python app runs from the top of main.py to the bottom
#   - printing with print()
#   - waiting with time.sleep_ms() and measuring time with time.ticks_ms()
#
# Run it with the Run button (or Ctrl/Cmd+Enter). The text appears in the IDE's
# Output panel (and on the Cardputer's screen when you start the app there).
# Esc on the Cardputer, holding G0 for a second, or the IDE's Stop button stops an app.
#
# This is MicroPython: Python 3 made small enough for microcontrollers. `time` here
# is MicroPython's version, with sleep_ms() and ticks_ms() besides sleep().
#
# Same lesson in C: tutorials/01_hello_c

import time

print("Hello, Cardputer!")

start = time.ticks_ms()            # milliseconds since the Cardputer started

for i in range(1, 6):              # 1, 2, 3, 4, 5
    print("tick", i, "of 5")
    # Sleep for 500 ms. While this app sleeps, the rest of the system (Wi-Fi, the
    # screen, ...) keeps running.
    time.sleep_ms(500)

# ticks_diff() is the safe way to subtract two tick values (the counter wraps around)
took = time.ticks_diff(time.ticks_ms(), start)
print("done in", took, "ms")
