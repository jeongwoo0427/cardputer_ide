# Tutorial 09 - Battery voltage with the ADC (Python)
#
# What you learn
#   - the ADC (analog to digital converter): measures a voltage on a pin
#   - machine.ADC: read_u16() for a raw 0-65535 value, read_uv() for calibrated
#     microvolts (the chip's factory calibration)
#   - attenuation: ADC.ATTN_11DB measures up to about 3.1 V
#   - a voltage divider: the battery (up to 4.2 V) goes through two equal resistors,
#     so the pin sees half of it
#
# The battery is on GPIO10. Shows its voltage and a rough charge level for 20 s.
#
# Same lesson in C: tutorials/09_battery_c (esp_adc oneshot + calibration)
from machine import ADC
import lcd
import cardputer as cp
import time

BG = lcd.color565(16, 18, 26)
FG = lcd.color565(230, 230, 230)
GOOD = lcd.color565(110, 220, 130)
LOW = lcd.color565(255, 105, 95)

adc = ADC(cp.BATTERY_ADC, atten=ADC.ATTN_11DB)


def percent(mv):
    # a Li-ion cell at rest: about 4.2 V full, 3.3 V empty (rough, and not linear)
    return min(100, max(0, (mv - 3300) * 100 // (4200 - 3300)))


lcd.fill(BG)
lcd.text("Battery", 8, 6, FG, BG, 1)
for t in range(40):
    # average 16 readings: single readings jump by a few millivolts
    pin_mv = sum(adc.read_uv() for _ in range(16)) // 16 // 1000
    bat_mv = pin_mv * 2                  # undo the 1:2 divider
    pct = percent(bat_mv)
    lcd.text("%d.%03d V  %3d %%" % (bat_mv // 1000, bat_mv % 1000, pct), 8, 40, FG, BG, 1)
    lcd.text("pin %d mV (half the battery)" % pin_mv, 8, 68, FG, BG)
    w = 220 * pct // 100
    lcd.fill_rect(10, 95, w, 20, GOOD if pct > 20 else LOW)
    lcd.fill_rect(10 + w, 95, 220 - w, 20, lcd.color565(40, 44, 58))
    if t % 4 == 0:
        print(bat_mv, "mV, about", pct, "%")
    time.sleep_ms(500)
