# Tutorial 07 - The keyboard chip, over I2C (Python)
#
# What you learn
#   - I2C: a two-wire bus where each chip has an address (machine.I2C)
#   - reading and writing a chip's registers (readfrom_mem / writeto_mem)
#   - how a keypad scanner works: the TCA8418 scans the key matrix and queues
#     "key went down / up" events in a FIFO
#   - turning a matrix position into the key printed on the keyboard
#
# Normally the firmware reads this chip for you (tutorial 06);
# cardputer.keyboard_init() hands it to the app. Esc still stops the app (the firmware
# watches the events the app reads) and so does G0.
#
# Datasheet: TI TCA8418, "I2C controlled keypad scan IC".
#
# Same lesson in C: tutorials/07_keyboard_chip_c
from machine import I2C
import cardputer as cp
import time

REG_INT_STAT = 0x02      # bit 0: key events waiting; write 1 to clear
REG_KEY_LCK_EC = 0x03    # bits 3..0: how many events are in the FIFO
REG_KEY_EVENT_A = 0x04   # reading it takes the oldest event off the FIFO

# The chip scans 7 rows x 8 columns; the Cardputer wires them as 4 rows x 14 keys.
KEYS = [
    ["`", "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "=", "Del"],
    ["Tab", "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "[", "]", "\\"],
    ["Fn", "Shift", "a", "s", "d", "f", "g", "h", "j", "k", "l", ";", "'", "Enter"],
    ["Ctrl", "Opt", "Alt", "z", "x", "c", "v", "b", "n", "m", ",", ".", "/", "Space"],
]

cp.keyboard_init()                 # the app reads the chip from now on
i2c = I2C(0)                       # the internal bus: SDA 8, SCL 9
addr = cp.KEYBOARD_ADDR            # 0x34
print("press keys; Esc stops")

while True:
    count = i2c.readfrom_mem(addr, REG_KEY_LCK_EC, 1)[0] & 0x0F
    for _ in range(count):
        ev = i2c.readfrom_mem(addr, REG_KEY_EVENT_A, 1)[0]
        pressed = ev >> 7                          # bit 7: 1 = down, 0 = up
        code = (ev & 0x7F) - 1                     # bits 6..0: 1 + row * 10 + column
        mr, mc = code // 10, code % 10             # position in the chip's matrix
        if mr >= 7 or mc >= 8:
            continue
        col = mr * 2 + (1 if mc > 3 else 0)        # position on the keyboard
        row = mc % 4
        print("event 0x%02x: %-5s %s" % (ev, KEYS[row][col], "down" if pressed else "up"))
    i2c.writeto_mem(addr, REG_INT_STAT, b"\x01")   # clear the interrupt flag
    time.sleep_ms(20)
