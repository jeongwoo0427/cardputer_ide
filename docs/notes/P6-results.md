# P6 device results — web IDE v1 (2026-12-19)

Device: Cardputer ADV, firmware 0.7.0-p6, Mac browser (Chromium) → `http://cardputer.local/`

| Item | Result |
|---|---|
| First IDE load (no cache) | 5.4 s: app.js 0.9 s, toolchain 0.5 s, compiler ready 2.8 s. 304 via ETag afterwards |
| Browser compile | hello 15 ms, blink 7–12 ms |
| Compile errors | red mark on the line + console `main.c:14: error: expression expected` |
| Save and open | `CardputerIDE/src/<app>/main.c` |
| Run → live output | blink: backlight toggled 6 times, exit 0, 2.9 s from save to end |
| Stop | Stop while running → `stopped` within 1 s (`-ECANCELED`) |
| Running apps with Wi-Fi on | ✅ (after the fix below) selftest 4/4, about 30 KB heap free while running |

## Problems found on the device

| Symptom | Cause | Fix |
|---|---|---|
| With Wi-Fi on, every app fails with `allocate linear memory failed` | 155 KB heap free, largest block 110 KB. Small allocations by the module loader split the big block and the 64 KB contiguous space disappears | reserve the linear memory size (pages × 64 KB + 4 KB) before loading and release it just before instantiate (`pf_wasm.c`) |

## Notes

- Only about 30 KB of heap is free while running. Apps asking for 2 pages (128 KB) or more fail → the error message shows the size needed and the largest block.
- IDE files are kept on the SD card gzipped only (377 KB in total).
