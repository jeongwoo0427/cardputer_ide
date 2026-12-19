# CPX flasher (Web Serial)

Writes `cpx_platform.bin` into the app partition M5Launcher created for CPX
(label starting with `cpx`), verifies it with MD5, resets, and shows the serial
log. It never writes below 0x10000 or outside that partition, so the
bootloader, partition table and Launcher are left alone.

Chrome only (Web Serial), from `http://localhost` (a secure context):

```sh
python3 tools/flasher/mkfw.py firmware/build/cpx_platform.bin ~/Downloads/cpx/cpx_platform.js
cp tools/flasher/flasher.html ~/Downloads/cpx/
nohup python3 -m http.server 8765 --bind 127.0.0.1 -d ~/Downloads/cpx >/dev/null 2>&1 &
open http://localhost:8765/flasher.html
```

The first time, click "USB 포트 선택" and pick the Cardputer; Chrome remembers it.
Automation hooks: `cpxFlash()`, `cpxReset()`, `cpxLog()`, `cpxState()`, `cpxReloadFw()`.
