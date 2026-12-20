# Tutorial 08 - Making sound (Python)
#
# What you learn
#   - digital audio: a stream of samples, here 16 000 a second, each a 16-bit signed
#     number that sets where the speaker cone is
#   - making a tone: one period of a sine wave, repeated at the note's frequency
#   - machine.I2S: MicroPython's audio interface (the codec is on sck 41, ws 43,
#     sd 42 for the speaker / 46 for the microphone)
#   - array('h'): a compact list of 16-bit numbers I2S can send as it is
#
# Plays a scale, then a short tune.
#
# Same lesson in C: tutorials/08_sound_c (esp_codec_dev)
from machine import I2S
from array import array
import math
import cardputer as cp

RATE = 16000
spk = I2S(0, sck=cp.I2S_SCK, ws=cp.I2S_WS, sd=cp.I2S_SPEAKER, mode=I2S.TX,
          bits=16, format=I2S.MONO, rate=RATE, ibuf=4000)
cp.speaker_volume(60)                     # 0-100


def tone(hz, ms, volume=8000):
    """Play a sine tone; hz = 0 is silence."""
    total = RATE * ms // 1000
    if hz <= 0:
        spk.write(bytearray(total * 2))   # zeros = silence
        return
    # one period of the wave, then send it as many times as the note lasts
    period = max(2, int(RATE / hz))
    wave = array("h", (int(math.sin(2 * math.pi * i / period) * volume) for i in range(period)))
    for _ in range(total // period):
        spk.write(wave)


# a C major scale
print("scale")
for hz in [261.63, 293.66, 329.63, 349.23, 392.00, 440.00, 493.88, 523.25]:
    tone(hz, 250)
tone(0, 300)

print("tune")
for hz, ms in [(392, 200), (392, 200), (440, 400), (392, 400), (523.25, 400), (493.88, 800)]:
    tone(hz, ms, 9000)
    tone(0, 30)

spk.deinit()
