# Tutorial 11 - A small game: Dodge (Python)
#
# Everything so far in one app: display (04, 05) + keyboard (06) + sound (08) +
# time and randomness.
#
# Blocks fall from the top; move with the arrow keys (Fn + , /) or a / d and don't
# get hit. Every block that passes scores a point; it gets faster as you go.
# Enter starts again after a crash; hold G0 to quit.
#
# The game loop is the heart of every game: read input -> update the world ->
# draw -> wait for the next frame. Here a frame is 30 ms.
#
# Same game in C: tutorials/11_game_c
from machine import I2S
from array import array
import lcd
import cardputer as cp
import random
import time

W, H = lcd.WIDTH, lcd.HEIGHT
TOP, PW, PH, BS = 16, 24, 8, 12
BG = lcd.color565(16, 18, 26)
FG = lcd.color565(230, 230, 230)
PLAYER = lcd.color565(80, 200, 255)
BLOCK = lcd.color565(255, 140, 40)
HIT = lcd.color565(255, 80, 80)

spk = I2S(0, sck=cp.I2S_SCK, ws=cp.I2S_WS, sd=cp.I2S_SPEAKER, mode=I2S.TX,
          bits=16, format=I2S.MONO, rate=16000, ibuf=2000)
cp.speaker_volume(50)


def beep(hz, ms):
    """A short square-wave beep."""
    period = 16000 // hz
    wave = array("h", (3000 if i < period // 2 else -3000 for i in range(period)))
    for _ in range(16 * ms // period):
        spk.write(wave)


def draw_score():
    lcd.text("score %d" % score, 4, 2, FG, BG)


def reset():
    global px, score, speed, blocks
    lcd.fill(BG)
    px = (W - PW) // 2
    score = 0
    speed = 2
    blocks = []                    # [x, y] of every falling block
    draw_score()


reset()
left = right = over = False
frame = 0
while True:
    # 1. input: keep track of which keys are held (presses AND releases)
    ev = cp.read_key(0)
    while ev:
        key, pressed, _ = ev
        if key in (cp.KEY_LEFT, ord("a"), ord(",")):
            left = pressed
        if key in (cp.KEY_RIGHT, ord("d"), ord("/")):
            right = pressed
        if over and pressed and key == cp.KEY_ENTER:
            over = False
            reset()
        ev = cp.read_key(0)
    if over:
        time.sleep_ms(30)
        continue

    # 2. update
    old_px = px
    if left and px > 0:
        px -= 4
    if right and px < W - PW:
        px += 4
    if frame % 25 == 0 and len(blocks) < 6:
        blocks.append([random.randint(0, W - BS), TOP])

    # 3. draw: erase what moved, draw it at the new place
    if px != old_px:
        lcd.fill_rect(old_px, H - PH - 2, PW, PH, BG)
    lcd.fill_rect(px, H - PH - 2, PW, PH, PLAYER)
    for b in blocks[:]:
        lcd.fill_rect(b[0], b[1], BS, speed, BG)           # the strip it leaves
        b[1] += speed
        if b[1] + BS >= H - PH - 2 and b[0] + BS > px and b[0] < px + PW:
            lcd.fill_rect(b[0], b[1], BS, BS, HIT)
            lcd.text("CRASH  Enter: again", 70, 55, HIT, BG)
            beep(150, 300)
            over = True
            break
        if b[1] >= H - BS:                                   # it got past: a point
            lcd.fill_rect(b[0], b[1], BS, H - b[1], BG)
            blocks.remove(b)
            score += 1
            draw_score()
            beep(1200, 20)
            if score % 10 == 0 and speed < 6:
                speed += 1
        else:
            lcd.fill_rect(b[0], b[1], BS, BS, BLOCK)
    frame += 1

    # 4. wait for the next frame
    time.sleep_ms(30)
