# Tutorial 13 - The web: HTTP and HTTPS requests (Python)
#
# What you learn
#   - requests.get(): fetch a page or an API reply
#   - status codes (200 = OK) and r.ok
#   - r.json(): the reply as Python dicts and lists
#   - HTTPS: certificates are checked against ESP-IDF's certificate bundle
#
# The Cardputer needs Wi-Fi for this: Network > Wi-Fi > join a network first.
#
# This asks the CardputerIDE update server which version is the newest (the same file
# Settings > Check for updates reads) and shows it.
#
# Sending data: requests.post(url, json={"temperature": 21.5}) sends JSON;
# data="text" sends text.
#
# Same lesson in C: tutorials/13_web_c
import requests
import lcd
import time

URL = "https://jeongwoo0427.github.io/cardputer_ide/latest/manifest.json"

BG = lcd.color565(16, 18, 26)
lcd.fill(BG)
lcd.text("Asking the update server...", 8, 8, lcd.color565(150, 155, 170), BG)

try:
    r = requests.get(URL, timeout=10)
except OSError as e:
    print("can't connect:", e)
    lcd.text("No connection: join Wi-Fi first", 8, 40, lcd.color565(255, 105, 95), BG)
    time.sleep_ms(3000)
    raise SystemExit(1)

print("status", r.status_code, "-", len(r.content), "bytes")
if r.ok:
    info = r.json()                      # {"version": "0.12.5", "firmware": {...}, ...}
    print("newest CardputerIDE:", info["version"])
    print("firmware size:", info["firmware"]["size"], "bytes")
    lcd.text("Newest CardputerIDE:", 8, 40, lcd.WHITE, BG)
    lcd.text(info["version"], 8, 62, lcd.color565(255, 140, 40), BG, 1)
else:
    lcd.text("Unexpected reply %d" % r.status_code, 8, 40, lcd.color565(255, 105, 95), BG)
time.sleep_ms(4000)
