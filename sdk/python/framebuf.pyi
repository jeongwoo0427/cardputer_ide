"""Drawing into a buffer in memory (MicroPython's framebuf).

For the Cardputer use RGB565 and show the buffer with lcd.blit_buffer():

    buf = bytearray(120 * 40 * 2)
    fb = framebuf.FrameBuffer(buf, 120, 40, framebuf.RGB565)
    fb.fill(0)
    fb.text("hi", 0, 0, 0xFFFF)
    lcd.blit_buffer(buf, 0, 0, 120, 40)

A full-screen buffer (64 KB) is more than a Python app has: draw in strips.
"""

MONO_VLSB: int = 0
RGB565: int = 1    # 16 bits a pixel: what lcd.blit_buffer() takes
GS4_HMSB: int = 2
MONO_HLSB: int = 3
MONO_HMSB: int = 4
GS2_HMSB: int = 5
GS8: int = 6


class FrameBuffer:
    """A w x h image in buf (2 bytes a pixel for RGB565)."""

    def __init__(self, buf, width: int, height: int, format: int, stride: int = None) -> None:
        """Wrap buf (a bytearray of width * height * 2 bytes for RGB565)."""

    def fill(self, c: int) -> None:
        """Fill the whole buffer."""

    def pixel(self, x: int, y: int, c: int = None) -> int:
        """pixel(x, y) reads a pixel, pixel(x, y, c) sets it."""

    def hline(self, x: int, y: int, w: int, c: int) -> None:
        """A horizontal line."""

    def vline(self, x: int, y: int, h: int, c: int) -> None:
        """A vertical line."""

    def line(self, x1: int, y1: int, x2: int, y2: int, c: int) -> None:
        """A line between two points."""

    def rect(self, x: int, y: int, w: int, h: int, c: int, f: bool = False) -> None:
        """A rectangle; f=True fills it."""

    def fill_rect(self, x: int, y: int, w: int, h: int, c: int) -> None:
        """A filled rectangle."""

    def ellipse(self, x: int, y: int, xr: int, yr: int, c: int, f: bool = False, m: int = 0xF) -> None:
        """An ellipse centred on x, y with radii xr, yr; f=True fills it."""

    def poly(self, x: int, y: int, coords, c: int, f: bool = False) -> None:
        """A polygon from an array('h') of x, y pairs, offset by x, y."""

    def text(self, s: str, x: int, y: int, c: int = 1) -> None:
        """Text in the built-in 8 x 8 font."""

    def scroll(self, xstep: int, ystep: int) -> None:
        """Shift the contents (leaves the uncovered part as it was)."""

    def blit(self, fbuf, x: int, y: int, key: int = -1, palette=None) -> None:
        """Draw another FrameBuffer onto this one; pixels of colour key are skipped."""
