# Tutorial 18 - Synth (Python)
#
# What you learn
#   - playing a melody written as text: notes, lengths, chords, rests, tempo
#   - choosing a sound and turning its knobs
#   - playing single notes yourself (note on / note off), here from the keyboard
#
# The sounds are the Synth app's (Apps > Synth). Make your own there, save it, and use its
# name here; melodies you record there play with synth.play_file("melody-0001").
#
# Same lesson in C: tutorials/18_synth_c

import time
import synth
import cardputer

# 1. a melody: "Ode to Joy". A note's length is in beats, ":2" = two beats.
synth.instrument("epiano")
print("Ode to Joy on the electric piano")
synth.play("T150 E4 E F G | G F E D | C C D E | E:1.5 D:1/2 D:2")
synth.wait()

# 2. chords: notes joined with "+" sound together
synth.instrument("strings")
print("chords on strings")
synth.play("T90 C4+E4+G4:2 A3+C4+E4:2 F3+A3+C4:2 G3+B3+D4:2 C4+E4+G4:4")
synth.wait()

# 3. turn a knob while it plays: the filter opens and closes
synth.instrument("bass")
synth.play("T120 C2:1/2 C3 C2 C3 Eb2 Eb3 F2 F3 C2 C3 C2 C3 G1 G2 Bb1 B1")
cutoff = 200
while synth.playing():
    synth.set("cutoff", cutoff)
    cutoff = 200 if cutoff > 3000 else cutoff * 1.08
    time.sleep_ms(40)

# 4. play it yourself: A S D F G H J K are C4 to C5, as long as you hold them.
#    Keys come down and up as two events (tutorial 06). Esc stops the app.
synth.instrument("chip")
print("hold a s d f g h j k to play, Esc to stop")
notes = {"a": "C4", "s": "D4", "d": "E4", "f": "F4", "g": "G4", "h": "A4", "j": "B4", "k": "C5"}
while True:
    ev = cardputer.read_key(1000)
    if ev is None:
        continue
    key, pressed, mods = ev
    name = notes.get(chr(key)) if key < 128 else None
    if name:
        if pressed:
            synth.note_on(name, 110)
        else:
            synth.note_off(name)
