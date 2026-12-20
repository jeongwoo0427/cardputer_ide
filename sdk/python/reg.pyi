"""Peripheral registers, as REG_READ / REG_WRITE in C.

Only the peripheral window 0x60000000-0x600D0FFF is allowed.

    GPIO_OUT_W1TS = 0x60004008
    reg.write(GPIO_OUT_W1TS, 1 << 3)     # set GPIO3 high
"""


def read(addr: int) -> int:
    """Read a 32-bit register."""


def write(addr: int, value: int) -> None:
    """Write a 32-bit register."""
