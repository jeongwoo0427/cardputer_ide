# Tutorial 16 - IR remote control: send and receive (Python)
#
# What you learn
#   - how IR remotes talk: a 38 kHz blinking LED, switched on and off in a pattern
#   - the NEC protocol: a 9 ms header, then address and command bytes (each followed by its
#     inverse, so errors show), sent as short / long gaps
#   - sending from the Cardputer's IR LED (G44) and decoding with a receiver module
#
# Sending needs nothing extra: point the top of the Cardputer at the device. Many TVs,
# LED strips and fans with cheap remotes use NEC; find your remote's codes by receiving
# them first.
# Receiving needs an IR receiver module (VS1838B, TSOP38238, M5Stack IR unit): OUT to G1,
# VCC to 3.3V or 5V, GND to GND. Without one, the lesson still sends.
#
# Keys: 0-9 send command 0-9 to ADDRESS, Enter ends. Codes the receiver catches (from any
# remote, or the Cardputer's own LED bouncing off a wall) are shown; press Space to send
# the last code caught - a tiny learning remote.
#
# Same lesson in C: tutorials/16_ir_remote_c
import ir
import cardputer as cp
import lcd
import time

RX_PIN = 1
ADDRESS = 0x00
HI = lcd.color565(255, 140, 0)

lcd.fill(lcd.BLACK)
lcd.text("IR remote", 4, 4, lcd.WHITE, lcd.BLACK, 1)
lcd.text("0-9 send, Space resend, Enter end", 4, 30, lcd.WHITE, lcd.BLACK)

try:
    rx = ir.Receiver(RX_PIN)
    lcd.text("receiver on G1", 4, 46, lcd.WHITE, lcd.BLACK)
except OSError:
    rx = None
    lcd.text("no receiver", 4, 46, lcd.WHITE, lcd.BLACK)

last = None                      # (addr, cmd) last caught
while True:
    ev = cp.read_key(0)
    if ev and ev[1]:
        key = ev[0]
        if key == cp.KEY_ENTER:
            break
        code = None
        if ord("0") <= key <= ord("9"):
            code = (ADDRESS, key - ord("0"))
        elif key == ord(" ") and last:
            code = last
        if code:
            ir.send_nec(*code)
            lcd.text("sent  %04X %02X   " % code, 4, 70, HI, lcd.BLACK, 1)
    if rx:
        got = rx.read_nec(50)    # waits up to 50 ms: also the loop's pace
        if got:
            lcd.text("got   %04X %02X   " % got, 4, 100, lcd.WHITE, lcd.BLACK, 1)
            print("NEC address 0x%04X command 0x%02X" % got)
            last = got
    else:
        time.sleep_ms(50)
