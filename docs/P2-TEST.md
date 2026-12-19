# P2 device test — `cide run` over Wi-Fi

P2 goal: check that a single `cide run hello` on the Mac does **build → Wi-Fi upload → run → show the output**.

## 1. Wi-Fi settings file (SD card)

Create `CardputerIDE/wifi.txt` on the SD card. Copy `wifi.txt.example` from Downloads/CardputerIDE on the Mac, rename it and fill in the values.

```
ssid=YourNetworkName
password=YourPassword
host=cardputer-ide
```

- Only 2.4 GHz Wi-Fi works (the ESP32-S3 has no 5 GHz).
- It must be on the same access point as the Mac.
- The file lives only on the SD card and is never committed. The platform writes nothing to the NVS area it shares with the Launcher.

## 2. Install the platform

Install `CardputerIDE/cardputer_ide.bin` (v0.3.0-p2) through the Launcher.

Screen:

```
CardputerIDE  0.3.0-p2
wifi: 192.168.x.x          ← green means connected
cardputer-ide.local
ready - cide run <app>
```

## 3. Run from the Mac

ESP-IDF must be installed (`docs/SETUP-macos.md`).

```sh
cd cardputer_ide
git pull
get_idf
tools/cide info            # check the connection
tools/cide run hello a b   # build → upload → run
```

Expected output:

```
[cide] building apps/hello ...
[cide] built apps/hello/build/hello.app.elf (1668 bytes)
[cide] uploaded hello.elf (1668 bytes) to cardputer-ide.local

=== run #1: /sdcard/CardputerIDE/apps/hello.elf ===
hello from an ELF app! argc=3
  argv[0] = hello
  argv[1] = a
  argv[2] = b
...
=== run #1: exit 42, 1500 ms, heap used ... B, leak 0 B ===
[cide] hello exited with 42
```

The backlight blinks 3 times and the screen shows `last hello: rc=42`.

- The first build of an app compiles all of ESP-IDF once, so it takes about a minute. After that it takes a few seconds.
- For convenience, add `export PATH="$HOME/<repo path>/tools:$PATH"` to `~/.zshrc` so typing `cide` is enough.

## 4. Try a new app

```sh
cide new blink
nvim apps/blink/main/main.c
cide run blink
```

## Troubleshooting

| Symptom | Check |
|---|---|
| Screen shows `wifi: no CardputerIDE/wifi.txt` | check the SD card path and file name (`CardputerIDE/wifi.txt`) |
| Stuck at `wifi: joining ...` | check it's 2.4 GHz and the password is right |
| `cannot reach cardputer-ide.local` | try the IP on the screen: `CIDE_HOST=192.168.x.x cide info` |
| The app never ends | `cide reboot` (a proper stop comes in P3) |
| `load failed` | the app uses a function the platform doesn't export. The log names the function |

## What to share

1. A photo of the screen (after Wi-Fi connects)
2. The whole output of `cide run hello a b`
3. If it failed, at which step and with what message
