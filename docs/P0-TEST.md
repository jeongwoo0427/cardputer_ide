# P0 device test

P0 goal: check that the platform installs through the Launcher and boots on the ADV. At the same time, gather what P1 needs (partitions, memory, screen orientation, I2C, SD).

## Preparation

- M0 done: ESP-IDF installed (a flash backup is optional — recommended if the Launcher holds firmware you want to keep)
- A microSD card formatted FAT32 (MBR)
- `cardputer_ide.bin`: build it yourself (`firmware/build/cardputer_ide.bin`) or use the file you were given

## Install

1. Create a `cide` folder on the SD card and copy `cardputer_ide.bin` into it.
2. Put the SD card in the Cardputer and power it on.
3. On the Launcher start screen, press **Enter** to open the Launcher menu.
4. SD → pick `CardputerIDE/cardputer_ide.bin` → install.
5. When it finishes, the device reboots into the platform.

To get back to the Launcher, power on again and press Enter on the start screen. If you press nothing, the installed platform starts by itself.

## Screen check

**1) Orientation test screen (3 seconds)**

- Are the red lines touching the very top and bottom of the screen?
- Are the green lines touching the very left and right?
- Is `TL` at the top left and `BR` at the bottom right?
- Is the text not mirrored?
- Are there no garbage pixel lines along the edges?

**2) Status screen**

```
CARDPUTERIDE
v0.0.1-p0  P0 diag
part <name> <size>K         ← the partition the Launcher created
  @0x...... flash 8MB
heap ...K max ...K        ← free memory
exec ...K max ...K mp:off ← memory for ELF apps
i2c 18 34 69              ← green means OK
sd  ...MB .. items        ← green means OK
uptime ..s
```

## Collecting the log

With the Cardputer connected to the Mac over USB:

```sh
cd firmware && get_idf
idf.py -p /dev/cu.usbmodem* monitor
```

Copy the whole log from boot up to the `P0 diagnostics done` line.

## What to share

1. A photo of the orientation test screen
2. A photo of the status screen
3. The whole serial log
4. If something went wrong, at which step and what happened

## If the screen looks wrong

Change it in `idf.py menuconfig` → `Platform: LCD orientation`.

| Symptom | Adjust |
|---|---|
| Left and right flipped | toggle Mirror X |
| Top and bottom flipped | toggle Mirror Y |
| Stripes at the edges, lines cut off | Column/Row offset (around 40/53, ±1–2 at a time) |
| Colors inverted (black background shows white) | toggle Invert colors |

After changing, rebuild with `idf.py build` and reinstall through the Launcher. Sending just the photos is fine too — I'll work out the values.
