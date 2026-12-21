"""Servo motors (SG90 and similar) on a PWM pin.

Wiring: signal (orange) to a free pin (G1-G6, G13, G15), red to 5V, brown to GND. Servos draw
current bursts; on USB power one small servo is fine, more need their own 5V supply (with
GND shared).

    from servo import Servo
    s = Servo(2)
    s.angle(90)                # to the middle
"""
from machine import PWM


class Servo:
    """A hobby servo: a pulse every 20 ms (50 Hz) whose width sets the angle,
    min_us at 0 degrees to max_us at max_angle."""

    def __init__(self, pin, *, freq=50, min_us=500, max_us=2500, max_angle=180):
        """pin: a machine.Pin or a pin number."""
        self._freq = freq
        self._min = min_us
        self._max = max_us
        self._range = max_angle
        self._angle = None
        self._pwm = PWM(pin, freq=freq, duty_u16=0)

    def pulse_us(self, us):
        """Send pulses of `us` microseconds."""
        self._pwm.duty_u16(int(us * self._freq * 65536 // 1000000))

    def angle(self, degrees=None):
        """Move to `degrees` (0 - max_angle); without an argument, the angle last set."""
        if degrees is None:
            return self._angle
        degrees = max(0, min(self._range, degrees))
        self.pulse_us(self._min + (self._max - self._min) * degrees / self._range)
        self._angle = degrees

    def release(self):
        """Stop the pulses: the servo goes limp."""
        self._pwm.duty_u16(0)
        self._angle = None

    def deinit(self):
        """Free the PWM channel."""
        self._pwm.deinit()
