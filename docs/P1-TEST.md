# P1 device test — running ELF apps

P1 goal: check that the platform can load and run a C program (ELF) from the SD card. Once this works, later lesson programs run without reinstalling the platform.

## What you need (Downloads/CardputerIDE on the Mac)

```
CardputerIDE/
├─ cardputer_ide.bin     # v0.2.0-p1 platform
└─ apps/
   └─ hello.elf         # test app (1.6 KB)
```

To build it yourself:

```sh
cd firmware && idf.py build          # → build/cardputer_ide.bin
cd ../apps/hello && idf.py build     # → build/hello.app.elf  (copy to the SD card as hello.elf)
```

## Install

1. Copy the whole `cide` folder over the top level of the SD card. `CardputerIDE/apps/hello.elf` must exist.
2. Reinstall `CardputerIDE/cardputer_ide.bin` from the Launcher.

## Check

At boot you get the LCD test (1.5 seconds) → the status screen, and then the hello app runs by itself.

- **The screen backlight blinks 3 times** ← proof that the ELF app drove the hardware itself
- The two bottom lines of the status screen:

```
elf OK rc=42 1668B load ..ms     ← the app returned 42 from main()
elf used ..K, leak 0B            ← memory the app used, leak after unloading
```

On failure, `elf FAIL err=...` appears in red.

## What to share

1. Whether the backlight blinked 3 times
2. A photo of the status screen (especially the two `elf` lines)
3. If possible, the serial log from `hello from an ELF app!` to `exited with 42`
