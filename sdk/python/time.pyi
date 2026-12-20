"""Waiting and measuring time (MicroPython's time).

    start = time.ticks_ms()
    time.sleep_ms(500)
    print(time.ticks_diff(time.ticks_ms(), start))
"""


def sleep(seconds: float) -> None:
    """Wait; the rest of the system keeps running."""


def sleep_ms(ms: int) -> None:
    """Wait ms milliseconds."""


def sleep_us(us: int) -> None:
    """Wait us microseconds."""


def ticks_ms() -> int:
    """Milliseconds since boot. It wraps around: compare with ticks_diff()."""


def ticks_us() -> int:
    """Microseconds since boot. It wraps around: compare with ticks_diff()."""


def ticks_diff(end: int, start: int) -> int:
    """end - start for two ticks_ms() / ticks_us() values, right across a wrap-around."""
