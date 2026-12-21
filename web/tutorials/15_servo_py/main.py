# Tutorial 15 - Servo motors (Python)
#
# What you learn
#   - how a hobby servo works: a pulse every 20 ms, its width (0.5-2.5 ms) sets the angle
#   - PWM at 50 Hz, through the servo library (servo.py, added to your app by the IDE;
#     open it with F12 on "servo" to see the few lines it takes)
#   - moving smoothly: small steps instead of one jump
#
# Wiring (SG90 and similar): signal (orange) to G2, red to 5V, brown to GND. One small servo
# is fine on USB power; bigger or several servos need their own 5V supply (GND shared).
#
# Keys: Left / Right move by 10 degrees, 0 / 5 / 9 go to 0, 90 and 180, Space sweeps,
# Enter ends.
#
# Same lesson in C: tutorials/15_servo_c
from servo import Servo
import cardputer as cp
import lcd
import time

PIN = 2
BAR = lcd.color565(255, 140, 0)
DARK = lcd.color565(32, 32, 32)

s = Servo(PIN, min_us=500, max_us=2500)
angle = 90
s.angle(angle)


def show():
    lcd.text("%3d deg " % angle, 4, 40, lcd.WHITE, lcd.BLACK, 1)
    w = angle * 232 // 180
    lcd.fill_rect(4, 70, w, 12, BAR)
    lcd.fill_rect(4 + w, 70, 232 - w, 12, DARK)


def move_to(target):
    """2 degrees every 10 ms: about 0.9 s for the full 180."""
    global angle
    while angle != target:
        angle += 2 if target > angle else -2
        if abs(target - angle) < 2:
            angle = target
        s.angle(angle)
        time.sleep_ms(10)
    show()


lcd.fill(lcd.BLACK)
lcd.text("Servo on G2", 4, 4, lcd.WHITE, lcd.BLACK, 1)
lcd.text("Left/Right 0 5 9 Space Enter", 4, 100, lcd.WHITE, lcd.BLACK)
show()

while True:
    ev = cp.read_key(1000)
    if not ev or not ev[1]:
        continue
    key = ev[0]
    if key == cp.KEY_ENTER:
        break
    elif key == cp.KEY_LEFT:
        move_to(max(0, angle - 10))
    elif key == cp.KEY_RIGHT:
        move_to(min(180, angle + 10))
    elif key == ord("0"):
        move_to(0)
    elif key == ord("5"):
        move_to(90)
    elif key == ord("9"):
        move_to(180)
    elif key == ord(" "):
        for a in (0, 180, 90):
            move_to(a)

s.release()
