# P3 device test — running WebAssembly apps

P3 goal: check that the Cardputer can run C apps compiled in the browser (WebAssembly). This is the last technical check before building the web IDE.

## Preparation (SD card)

Unzip `cide-p3.zip` and copy the `cide` folder over the top level of the SD card.

```
CardputerIDE/
├─ cardputer_ide.bin      # v0.4.0-p3
├─ wifi.txt.example
└─ apps/
   ├─ selftest.wasm      # C → WebAssembly self-test
   ├─ crash.wasm         # an app that crashes on purpose (checks the platform survives)
   └─ hello.elf          # native ELF (P1)
```

With `CardputerIDE/wifi.txt` present, Wi-Fi connects too (the test works without it).

## Install and check

1. Install `CardputerIDE/cardputer_ide.bin` from the Launcher.
2. When the status screen appears after boot, the two apps run one after the other by themselves.

Expected:

- **The backlight blinks 3 times, then goes off briefly and comes back.** The first 3 come from `gpio_set_level`, the last from writing the register directly with `REG_WRITE`.
- At the bottom of the screen:

```
selftest: rc=0 used ..K      ← green: all 4 checks passed
crash: memory access out of…  ← green: only the app stopped, the platform is fine
```

- If the screen keeps updating (the `up …s` number goes up), the platform is alive.

## What to share

1. A photo of the screen (including the selftest and crash lines)
2. If possible, the serial log: the `pf_wasm` and `selftest:` lines — especially `heap ... -> ...` (memory used by the WebAssembly app)
