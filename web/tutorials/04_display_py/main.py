# Tutorial 04 - Drawing on the display (Python)
#
# What you learn
#   - RGB565 colours: 5 bits red, 6 green, 5 blue in one 16-bit number
#   - the lcd module: fill, fill_rect, rect, line (the same calls as the common
#     MicroPython st7789 drivers)
#   - MicroPython's framebuf: draw into a buffer in memory, then show it in one go
#     with lcd.blit_buffer() - no flicker, and anything framebuf can draw
#
# The panel is 240 x 135 pixels. A full-screen RGB565 buffer would need 64 KB,
# more than a Python app has, so the gradient is drawn in strips of 16 lines.
#
# Same lesson in C: tutorials/04_display_c
import lcd
import framebuf
import time

W, H = lcd.WIDTH, lcd.HEIGHT

# 1. colour bars
for i, c in enumerate([lcd.RED, lcd.GREEN, lcd.BLUE, lcd.WHITE]):
    lcd.fill_rect(i * (W // 4), 0, W // 4, H, c)
print("colour bars")
time.sleep_ms(1500)

# 2. a gradient, 16 lines at a time through a framebuf
STRIP = 16
buf = bytearray(W * STRIP * 2)                 # 2 bytes a pixel
fb = framebuf.FrameBuffer(buf, W, STRIP, framebuf.RGB565)
for y0 in range(0, H, STRIP):
    rows = min(STRIP, H - y0)
    for y in range(rows):
        for x in range(0, W, 4):               # 4-pixel steps: Python is slower than C
            fb.fill_rect(x, y, 4, 1, lcd.color565(x * 255 // W, (y0 + y) * 255 // H, 128))
    lcd.blit_buffer(buf, 0, y0, W, rows)
print("gradient")
time.sleep_ms(1500)

# 3. shapes straight on the screen
lcd.fill(lcd.color565(16, 18, 26))
for i in range(6):
    lcd.fill_rect(10 + i * 30, 15 + i * 12, 60, 40, lcd.color565(40 * i, 255 - 40 * i, 200))
lcd.rect(2, 2, W - 4, H - 4, lcd.WHITE)
lcd.line(0, 0, W - 1, H - 1, lcd.YELLOW)
print("rectangles")
time.sleep_ms(3000)
