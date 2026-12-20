"""ESP-IDF style GPIO calls (the older CardputerIDE module; machine.Pin does the same)."""

MODE_DISABLE: int = 0
MODE_INPUT: int = 1
MODE_OUTPUT: int = 2
MODE_INPUT_OUTPUT: int = 3
MODE_OUTPUT_OD: int = 6
MODE_INPUT_OUTPUT_OD: int = 7


def config(pin: int, mode: int, *, pull_up: bool = False, pull_down: bool = False) -> None:
    """Set up one pin, like ESP-IDF's gpio_config()."""


def set_level(pin: int, level: int) -> None:
    """Drive an output: 0 low, 1 high."""


def get_level(pin: int) -> int:
    """Read a pin: 0 or 1."""
