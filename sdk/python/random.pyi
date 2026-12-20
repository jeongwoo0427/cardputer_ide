"""Random numbers (MicroPython's random), seeded from the hardware random number
generator when the module is imported."""


def getrandbits(n: int) -> int:
    """A random number with n bits (n up to 32)."""


def seed(n: int = None) -> None:
    """Start the sequence again from n (the same n gives the same numbers)."""


def randrange(start: int, stop: int = None, step: int = 1) -> int:
    """A random number from range(start, stop, step)."""


def randint(a: int, b: int) -> int:
    """A random integer from a to b, both included."""


def choice(seq):
    """A random element of seq."""


def random() -> float:
    """A random float from 0.0 up to (not including) 1.0."""


def uniform(a: float, b: float) -> float:
    """A random float between a and b."""
