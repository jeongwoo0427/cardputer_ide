"""WS2812 / SK6812 RGB LED strips (MicroPython's standard neopixel module).

Wire the strip's DIN to a free pin (G1-G6, G13, G15), 5V and GND to the Grove port.
Up to two strips of up to 512 LEDs.

    from machine import Pin
    from neopixel import NeoPixel
    np = NeoPixel(Pin(2), 8)
    np[0] = (255, 0, 0)        # first LED red
    np.fill((0, 0, 32))        # all dim blue
    np.write()                 # send the colours
"""


class NeoPixel:
    """A strip of n LEDs on a pin. Colours are (r, g, b) tuples, 0-255 each, or (r, g, b, w)
    with bpp=4 (RGBW strips)."""

    def __init__(self, pin, n: int, *, bpp: int = 3, timing: int = 1) -> None:
        """pin: a machine.Pin or a pin number; n: LEDs on the strip."""

    def __len__(self) -> int:
        """How many LEDs."""

    def __setitem__(self, index: int, color: tuple) -> None:
        """Set one LED's colour in the buffer (shown at write())."""

    def __getitem__(self, index: int) -> tuple:
        """One LED's colour in the buffer."""

    def fill(self, color: tuple) -> None:
        """Set every LED's colour in the buffer."""

    def write(self) -> None:
        """Send the buffer to the strip."""

    def deinit(self) -> None:
        """Free the strip (done for you when the app ends)."""
