"""JSON text <-> Python values (MicroPython's json)."""


def dumps(obj, separators=None) -> str:
    """A value as JSON text: dumps({"a": 1}) -> '{"a": 1}'."""


def loads(s):
    """JSON text (str or bytes) as a value."""


def dump(obj, stream, separators=None) -> None:
    """Write a value as JSON to a file."""


def load(stream):
    """Read JSON from a file."""
