"""The Cardputer board: keyboard, sensors, pins and chip addresses.

    import cardputer as cp
    ev = cp.read_key(1000)
    if ev:
        key, pressed, mods = ev
"""

# pins
BUTTON_G0: int = 0      # the side button (pressing it stops the app)
BACKLIGHT: int = 38     # display backlight (PWM)
IR_TX: int = 44         # infrared LED
BATTERY_ADC: int = 10   # battery voltage through a 1:2 divider (machine.ADC)
I2S_SCK: int = 41       # audio bit clock
I2S_WS: int = 43        # audio word select (left / right)
I2S_SPEAKER: int = 42   # audio data to the speaker
I2S_MIC: int = 46       # audio data from the microphone

# I2C addresses on the internal bus, machine.I2C(0)
KEYBOARD_ADDR: int = 0x34   # TCA8418 keypad scanner
CODEC_ADDR: int = 0x18      # ES8311 audio codec
IMU_ADDR: int = 0x69        # BMI270 motion sensor

# keys besides characters (read_key)
KEY_BACKSPACE: int = 0x08
KEY_TAB: int = 0x09
KEY_ENTER: int = 0x0A
KEY_ESC: int = 0x1B     # never reaches an app: Esc stops it
KEY_DELETE: int = 0x7F  # Fn + Backspace
KEY_UP: int = 0x100     # Fn + ;
KEY_DOWN: int = 0x101   # Fn + .
KEY_LEFT: int = 0x102   # Fn + ,
KEY_RIGHT: int = 0x103  # Fn + /
KEY_F1: int = 0x110     # Fn + 1; F2-F12 follow (Fn + 2 ... =)

# modifier bits (the mods of read_key)
MOD_SHIFT: int = 0x01
MOD_FN: int = 0x02
MOD_CTRL: int = 0x04
MOD_ALT: int = 0x08
MOD_OPT: int = 0x10


def read_key(timeout_ms: int = 0) -> tuple:
    """Wait up to timeout_ms for a key event: None, or (key, pressed, mods).

    key is a character code (chr(key)) or a KEY_* value; pressed is True when the
    key went down and False when it came up; mods has the MOD_* bits held. From the
    first call on, keys go to the app instead of the firmware (Esc and G0 still stop
    the app)."""


def keyboard_init() -> None:
    """Hand the keyboard chip (TCA8418, I2C 0x34) to the app: read its event FIFO
    with machine.I2C(0). The firmware sets the chip up again when the app ends."""


def imu_init() -> None:
    """Start the BMI270 motion sensor (loads its config file; accelerometer +-8 g,
    4096 counts per g). Then read it with machine.I2C(0) at IMU_ADDR."""


def speaker_volume(pct: int) -> None:
    """This app's share of the speaker volume, 0-100 (100 = as loud as the user set it with
    Fn+[ / Fn+] or Settings > Volume). Open a machine.I2S in TX mode first."""


def volume() -> int:
    """The user's speaker volume, 0-100 in steps of 10 (0 = muted). Read only: the user
    sets it with Fn+[ / Fn+] or Settings > Volume."""


def mic_gain(db: int) -> None:
    """Microphone gain in dB. Open a machine.I2S in RX mode first."""
