# P0 device results

## Round 1 (v0.0.1-p0, 2026-12-19)

Boot, screen, I2C and SD all work.

| Item | Result | Meaning |
|---|---|---|
| Install | installed through the Launcher, boots fine | deployment path settled |
| Partition | `cpxpla…` 320K @0x170000 | the Launcher creates a partition sized to the app → no fixed size limit |
| Heap | 356K internal free, largest block 304K | before Wi-Fi |
| Executable heap | 325K, largest block 304K, memory protection off | plenty of room for ELF apps (Wi-Fi expected to take about 50–80K) |
| I2C | 0x18, 0x34, **0x69** | the BMI270 is at 0x69, not 0x68 (SDO=High). First case where reality differed from the docs |
| SD | 60940 MB, 16 entries at the root | SPI3 + FAT fine |
| Screen orientation | top/bottom OK, text OK, **right green line off screen** | column offset (GAP X) off by 1 pixel |

## Round 2 (v0.0.2-p0) — what to check

- At boot, `GAP X 38` to `GAP X 42` are shown for 3 seconds each.
- Find **the value where both the left and right green lines touch the edges** → make it the default.
- Check that the `i2c` line on the status screen is green (0x69 applied).

## Round 2 results (v0.0.2-p0)

- GAP X 38: left green line not visible / GAP X 39: right green line not visible
- → no value shows both lines. 239 columns are actually visible; the edge pixel is hidden under the case bezel.
- **GAP X = 39 settled** (x=0 visible, x=239 hidden). GAP Y = 53 is fine top and bottom.
- The offset sweep can be turned on again with `menuconfig → Platform: LCD orientation → Boot-time column offset sweep`.
