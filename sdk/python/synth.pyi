"""The synthesizer: play notes and melodies on the speaker.

The same sound engine as the Synth app (Apps > Synth): two oscillators, a filter, an
envelope and an LFO, 8 notes at once. The speaker starts on the first call.

    import synth
    synth.instrument("epiano")
    synth.play("T120 C4 E4 G4 C5:2  C4+E4+G4:2")
    synth.wait()

Music text: tokens separated by spaces (or "|" bar lines)
    C4 D#4 Eb5        a note; the octave can be left out (the last one is used; start: 4)
    C4:2  E:1/2  G:.5 its length in beats (left out: the last length; start: 1)
    C4+E4+G4:2        a chord
    R:1  (or -:1)     a rest
    T140              tempo in beats per minute (start: 120)
    V80               loudness in % (start: 100)
    @bass             switch to a built-in sound
    # ...             a comment to the end of the line
"""


def instrument(name: str) -> None:
    """Choose the sound: epiano organ bass lead pad pluck bell chip strings brass, or one
    saved in the Synth app. ValueError if there is none with that name."""


def set(knob: str, value: float) -> None:
    """Turn a knob of the sound: wave1 wave2 (0 sine, 1 triangle, 2 saw, 3 square, 4 pulse,
    5 noise), mix, semi2, detune, attack, decay, sustain, release, cutoff, resonance, env_amt,
    lfo_target (0 off, 1 pitch, 2 filter, 3 volume), lfo_rate, lfo_depth, gain."""


def play(music: str) -> None:
    """Start playing music text and return at once (it replaces what plays).
    ValueError if it can't be read."""


def play_file(name: str) -> None:
    """Play a melody recorded in the Synth app, e.g. "melody-0001", with its sound."""


def playing() -> bool:
    """True while music plays or notes still sound."""


def wait() -> None:
    """Wait until the music ends (Stop still works)."""


def note_on(note, velocity: int = 100) -> None:
    """Start a note: "C4" or a MIDI number (60 = C4, 69 = A4); velocity 1..127."""


def note_off(note) -> None:
    """Let a note go (it fades with the sound's release)."""


def stop() -> None:
    """Stop the music and every note."""


def note(name: str) -> int:
    """"C4" -> 60."""
