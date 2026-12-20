"""The Cardputer's 240 x 135 display (ST7789), colours in RGB565.

Drawing calls go straight to the screen. For flicker-free drawing, draw into a
framebuf.FrameBuffer (RGB565) and show it with blit_buffer().

    import lcd
    lcd.fill(lcd.BLACK)
    lcd.text("Hello", 10, 10, lcd.WHITE, lcd.BLACK, 1)
"""

WIDTH: int = 240    # pixels across
HEIGHT: int = 135   # pixels down

BLACK: int = 0x0000
WHITE: int = 0xFFFF
RED: int = 0xF800
GREEN: int = 0x07E0
BLUE: int = 0x001F
YELLOW: int = 0xFFE0
CYAN: int = 0x07FF
MAGENTA: int = 0xF81F


def color565(r: int, g: int, b: int) -> int:
    """A colour from 8-bit red, green, blue (0-255 each): 5 bits red, 6 green, 5 blue."""


def fill(color: int) -> None:
    """Fill the whole screen."""


def pixel(x: int, y: int, color: int) -> None:
    """Set one pixel."""


def fill_rect(x: int, y: int, w: int, h: int, color: int) -> None:
    """A filled rectangle, top left corner at x, y."""


def rect(x: int, y: int, w: int, h: int, color: int) -> None:
    """A rectangle outline."""


def hline(x: int, y: int, w: int, color: int) -> None:
    """A horizontal line w pixels long."""


def vline(x: int, y: int, h: int, color: int) -> None:
    """A vertical line h pixels long."""


def line(x0: int, y0: int, x1: int, y1: int, color: int) -> None:
    """A line from x0, y0 to x1, y1."""


def text(s: str, x: int, y: int, fg: int = WHITE, bg: int = BLACK, font: int = 0) -> None:
    """Text in the firmware's fonts: font 0 is 7 x 12 pixels a character, font 1 is
    12 x 20. The background colour paints the box behind each character, so new
    text covers old text."""


def blit_buffer(buf, x: int, y: int, w: int, h: int) -> None:
    """Copy a w x h RGB565 buffer (a framebuf.FrameBuffer's bytearray) to the screen at x, y."""


def brightness(pct: int) -> None:
    """Backlight brightness for this app, 0-100 (the setting comes back when the app ends)."""
