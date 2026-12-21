"""IR remote control.

Sending uses the Cardputer's IR LED (G44) with a 38 kHz carrier: point the top of the
Cardputer at the TV. Receiving needs an IR receiver module (VS1838B, TSOP38238, M5Stack IR
Unit...) with OUT on a free pin (G1-G6, G13, G15), VCC on 3.3V or 5V and GND.

NEC is the protocol of most cheap remotes: an address (which device) and a command (which
key). Raw timings cover everything else: alternating mark (LED on) / space (off) lengths in
microseconds, starting with a mark.

    import ir
    ir.send_nec(0x00, 0x45)
    rx = ir.Receiver(1)                  # receiver OUT on G1
    print(rx.read_nec(1000))             # (addr, cmd) or None
"""


def send_nec(addr: int, cmd: int) -> None:
    """Send one NEC frame. addr 0-0xFF (sent with its inverse) or 0x100-0xFFFF (extended NEC);
    cmd 0-0xFF."""


def send_raw(timings: list, carrier: int = 38000) -> None:
    """Send marks and spaces (us), starting with a mark; up to 255 of them."""


class Receiver:
    """An IR receiver module on a pin (one at a time)."""

    def __init__(self, pin) -> None:
        """pin: a machine.Pin or a pin number."""

    def read_nec(self, timeout_ms: int = -1):
        """Wait for a NEC frame: (addr, cmd), or None on timeout. Repeat codes (a key held
        down) are skipped. timeout_ms -1 waits for good."""

    def read_raw(self, timeout_ms: int = -1):
        """Wait for any frame: a list of marks / spaces in us (starting with a mark), or None."""

    def deinit(self) -> None:
        """Stop receiving (done for you when the app ends)."""
