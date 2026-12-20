# Tutorial 06 - Reading the keyboard (Python)
#
# What you learn
#   - key events: a key going down and coming up are two events
#   - waiting for input with a timeout instead of polling
#   - modifier keys and the arrow keys (Fn + ; , . /)
#   - moving something on screen with the keys
#
# cardputer.read_key(timeout_ms) returns None, or (key, pressed, mods):
#   key      a character code (chr(key) gives the character) or cardputer.KEY_*
#   pressed  True when the key went down, False when it came up
#   mods     cardputer.MOD_* bits held (Shift, Fn, Ctrl, Alt, Opt)
#
# While an app reads the keyboard every key goes to the app, Esc too: hold G0 for a
# second (or press Stop in the IDE) to stop it.
#
# Move the square with the arrow keys or w a s d. Type letters to see them at the
# bottom. Enter ends the app.
#
# Tutorial 07 reads the same keyboard straight from its chip, over I2C.
# Same lesson in C: tutorials/06_keys_c
import lcd
import cardputer as cp

BG = lcd.color565(16, 18, 26)
FG = lcd.color565(230, 230, 230)
BOX = lcd.color565(80, 200, 255)
SIZE = 16

lcd.fill(BG)
lcd.text("arrows / wasd move, Enter ends", 4, 2, FG, BG)
x, y = 112, 50
lcd.fill_rect(x, y, SIZE, SIZE, BOX)

MOVES = {
    cp.KEY_LEFT: (-8, 0), ord("a"): (-8, 0),
    cp.KEY_RIGHT: (8, 0), ord("d"): (8, 0),
    cp.KEY_UP: (0, -8), ord("w"): (0, -8),
    cp.KEY_DOWN: (0, 8), ord("s"): (0, 8),
}
typed = ""
while True:
    ev = cp.read_key(1000)           # wait up to 1 s; None if nothing happened
    if ev is None:
        continue
    key, pressed, mods = ev
    if not pressed:
        continue                     # only react to keys going down
    if key == cp.KEY_ENTER:
        break
    if key in MOVES:
        dx, dy = MOVES[key]
        lcd.fill_rect(x, y, SIZE, SIZE, BG)                  # erase
        x = min(max(x + dx, 0), lcd.WIDTH - SIZE)
        y = min(max(y + dy, 14), 116 - SIZE)
        lcd.fill_rect(x, y, SIZE, SIZE, BOX)                 # draw at the new place
    elif 32 <= key < 127 and len(typed) < 33:
        typed += chr(key)
        lcd.text(typed, 4, 120, FG, BG)
        print("key", hex(key), repr(chr(key)), "mods", hex(mods))
