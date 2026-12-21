# Tutorial 12 - Files on the SD card (Python)
#
# What you learn
#   - open() / read / write / close, and "with", which closes the file for you
#   - "r" read, "w" write (replaces the file), "a" append (adds to the end)
#   - os.mkdir and os.stat: making a folder, checking whether something exists
#   - keeping data between runs: a counter that goes up every time you run this
#
# The SD card is /sdcard and the current folder when an app starts, so
# open("x.txt") and open("/sdcard/x.txt") are the same file. Apps can read and
# write the whole card: don't delete the IDE's own files (CardputerIDE/).
#
# Same lesson in C: tutorials/12_files_c
import os
import time
import lcd

DIR = "/sdcard/tutorial_data"
COUNT = DIR + "/count.txt"
LOG = DIR + "/log.txt"


def exists(path):
    try:
        os.stat(path)
        return True
    except OSError:
        return False


# 1. the folder
if not exists(DIR):
    os.mkdir(DIR)
    print("made", DIR)

# 2. read the counter (a missing file means this is the first run)
runs = 0
if exists(COUNT):
    with open(COUNT) as f:
        runs = int(f.read().strip() or 0)
runs += 1

# 3. write it back: "w" replaces what was there
with open(COUNT, "w") as f:
    f.write("%d\n" % runs)

# 4. add a line to the log: "a" appends
with open(LOG, "a") as f:
    f.write("run %d at %d ms after boot\n" % (runs, time.ticks_ms()))

# 5. read the log back, line by line
print("this app has run %d time%s" % (runs, "" if runs == 1 else "s"))
n = 0
with open(LOG) as f:
    for line in f:
        n += 1
        print("  " + line, end="")
print("%d lines, %d bytes" % (n, os.stat(LOG)[6]))

# 6. and on the screen
BG = lcd.color565(16, 18, 26)
lcd.fill(BG)
lcd.text("run #%d" % runs, 8, 40, lcd.color565(255, 140, 40), BG, 1)
lcd.text("saved in " + DIR, 8, 80, lcd.color565(150, 155, 170), BG)
time.sleep_ms(3000)
