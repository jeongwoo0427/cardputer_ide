# Tutorial 05 - Text on the display (Python)
#
# What you learn
#   - lcd.text(): text in the firmware's fonts (font 0 = 7 x 12, font 1 = 12 x 20)
#   - formatting numbers with "%d" % x and "{}".format(x)
#     (this MicroPython build is kept small and has no f-strings)
#   - updating part of the screen: text with a background colour paints over
#     the old text, no clearing needed
#   - framebuf's own 8 x 8 font, for text inside a framebuf
#
# A counter runs for 10 seconds.
#
# Same lesson in C: tutorials/05_text_c
import lcd
import framebuf
import time

BG = lcd.color565(16, 18, 26)
ORANGE = lcd.color565(255, 140, 40)
GREY = lcd.color565(120, 126, 140)

lcd.fill(BG)
lcd.text("Text tutorial", 8, 6, ORANGE, BG, 1)
lcd.text("Small font: 34 characters a line", 8, 34, GREY, BG)

# framebuf text: 8 x 8 pixels a character, drawn into memory first
buf = bytearray(120 * 8 * 2)
fb = framebuf.FrameBuffer(buf, 120, 8, framebuf.RGB565)
fb.fill(BG)
fb.text("framebuf 8x8", 0, 0, lcd.WHITE)
lcd.blit_buffer(buf, 120, 120, 120, 8)

start = time.ticks_ms()
for i in range(101):
    ms = time.ticks_diff(time.ticks_ms(), start)
    lcd.text("count %3d" % i, 8, 60, lcd.WHITE, BG, 1)
    lcd.text("{}.{} s".format(ms // 1000, ms % 1000 // 100), 8, 88, GREY, BG, 1)
    time.sleep_ms(100)
lcd.text("done", 8, 116, ORANGE, BG)
time.sleep_ms(1500)
