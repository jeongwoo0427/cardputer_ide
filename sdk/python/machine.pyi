"""Hardware on the ESP32-S3: pins, PWM, ADC, I2C and I2S.

The MicroPython `machine` API, as on other MicroPython boards. The calls go to
the real ESP-IDF drivers on the Cardputer; anything an app opens is closed again
when it ends.
"""


class Pin:
    """A GPIO pin.

    Free pins: G1-G6, G13, G15 (top header and Grove); also G38 (backlight) and
    G44 (IR). G0 is the side button (pressing it stops the app). The flash and USB
    pins (19, 20, 26-32) raise ValueError; the display, SD card and keyboard pins
    are not blocked, but changing them upsets the firmware.

        led = Pin(3, Pin.OUT)
        button = Pin(4, Pin.IN, Pin.PULL_UP)
    """
    IN: int = 1          # input
    OUT: int = 3         # output (can be read back)
    OPEN_DRAIN: int = 7  # pulls low or lets go; needs a pull-up
    PULL_UP: int = 1     # internal pull-up: reads 1 when nothing drives the pin
    PULL_DOWN: int = 2   # internal pull-down: reads 0 when nothing drives the pin

    def __init__(self, id: int, mode: int = IN, pull: int = None, *, value: int = None) -> None:
        """Set up GPIO `id`. value= sets an output's level before it starts driving."""

    def init(self, mode: int = None, pull: int = None, *, value: int = None) -> None:
        """Change the mode, pull or level of the pin."""

    def value(self, x: int = None) -> int:
        """value() reads the pin: 0 or 1. value(x) drives an output (0 low, 1 high)."""

    def on(self) -> None:
        """Drive the pin high (1)."""

    def off(self) -> None:
        """Drive the pin low (0)."""

    def __call__(self, x: int = None) -> int:
        """pin() is pin.value(), pin(1) is pin.value(1)."""


class PWM:
    """Pulse width modulation: a pin switched on and off very fast.

    The duty (share of "on" time) sets how bright an LED looks or a servo's angle.
    Up to 7 channels; PWMs with the same frequency share a timer (3 timers).

        bl = PWM(Pin(38), freq=256, duty_u16=32768)    # the backlight at half
    """

    def __init__(self, pin: Pin, freq: int = 5000, *, duty_u16: int = None, duty: int = None) -> None:
        """Start PWM on `pin` (a Pin or a pin number). Default duty: half."""

    def freq(self, value: int = None) -> int:
        """freq() is the frequency in Hz; freq(hz) changes it."""

    def duty_u16(self, value: int = None) -> int:
        """Duty as 0-65535: 0 always off, 65535 always on."""

    def duty(self, value: int = None) -> int:
        """Duty as 0-1023 (older MicroPython API)."""

    def deinit(self) -> None:
        """Stop PWM and give the pin back."""


class ADC:
    """Analog to digital converter: the voltage on a pin.

    Pins 1-10 (ADC1). G10 is the battery through a 1:2 divider.

        bat = ADC(10, atten=ADC.ATTN_11DB)
        volts = bat.read_uv() / 1e6 * 2
    """
    ATTN_0DB: int = 0    # up to about 0.95 V
    ATTN_2_5DB: int = 1  # up to about 1.25 V
    ATTN_6DB: int = 2    # up to about 1.75 V
    ATTN_11DB: int = 3   # up to about 3.1 V (the default)

    def __init__(self, pin: int, *, atten: int = ATTN_11DB) -> None:
        """An ADC input on GPIO `pin` (1-10)."""

    def read_u16(self) -> int:
        """Raw reading scaled to 0-65535 (not calibrated)."""

    def read(self) -> int:
        """Raw 12-bit reading, 0-4095 (not calibrated)."""

    def read_uv(self) -> int:
        """Calibrated voltage at the pin in microvolts (the chip's factory calibration)."""

    def atten(self, value: int) -> None:
        """Change the attenuation (ADC.ATTN_*), i.e. the voltage range."""


class I2C:
    """An I2C bus: two wires, each chip on it has a 7-bit address.

    I2C(0): the internal bus (SDA 8, SCL 9) with the keyboard chip 0x34, the audio
    codec 0x18 and the motion sensor 0x69. I2C(1): the Grove port (SDA 2, SCL 1).

        i2c = I2C(0)
        print([hex(a) for a in i2c.scan()])
        who = i2c.readfrom_mem(0x69, 0x00, 1)[0]     # BMI270 chip id: 0x24
    """

    def __init__(self, id: int = 0, *, scl: int = None, sda: int = None, freq: int = 400000) -> None:
        """Open bus `id` (0 internal, 1 Grove). scl / sda are fixed by the board."""

    def scan(self) -> list:
        """Addresses (0x08-0x77) that answer."""

    def readfrom(self, addr: int, nbytes: int, stop: bool = True) -> bytes:
        """Read nbytes from the device at addr."""

    def readfrom_into(self, addr: int, buf, stop: bool = True) -> None:
        """Read into buf (bytearray) from the device at addr."""

    def writeto(self, addr: int, buf, stop: bool = True) -> int:
        """Write buf (bytes) to the device at addr."""

    def readfrom_mem(self, addr: int, memaddr: int, nbytes: int, *, addrsize: int = 8) -> bytes:
        """Read nbytes starting at register memaddr of the device at addr."""

    def readfrom_mem_into(self, addr: int, memaddr: int, buf, *, addrsize: int = 8) -> None:
        """Read registers starting at memaddr into buf."""

    def writeto_mem(self, addr: int, memaddr: int, buf, *, addrsize: int = 8) -> None:
        """Write buf to registers starting at memaddr: i2c.writeto_mem(0x34, 0x02, b"\\x01")."""


class I2S:
    """Digital audio to the speaker or from the microphone (ES8311 codec).

    One direction at a time. Speaker: sck=41, ws=43, sd=42, mode=I2S.TX.
    Microphone: sd=46, mode=I2S.RX. Samples are 16-bit signed.

        spk = I2S(0, sck=41, ws=43, sd=42, mode=I2S.TX, bits=16,
                  format=I2S.MONO, rate=16000, ibuf=4000)
        cardputer.speaker_volume(60)
        spk.write(samples)       # array('h') or bytes
    """
    RX: int = 0      # receive: the microphone
    TX: int = 1      # transmit: the speaker
    MONO: int = 0    # one channel
    STEREO: int = 1  # two channels, left and right interleaved

    def __init__(self, id: int, *, sck: int, ws: int, sd: int, mode: int, bits: int, format: int, rate: int, ibuf: int) -> None:
        """Open the codec. rate: samples a second; ibuf: buffer size in bytes."""

    def write(self, buf) -> int:
        """Send samples to the speaker; waits while the buffer is full. Returns bytes written."""

    def readinto(self, buf) -> int:
        """Fill buf with samples from the microphone. Returns bytes read."""

    def deinit(self) -> None:
        """Close the codec."""
