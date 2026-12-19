# P3 device results — running WebAssembly apps (2026-12-19)

**Result: pass (v0.4.4-p3).** Checked on the device.

```
selftest: hello from WebAssembly, argc 3 argv[0] selftest
  blink took 1200 ms
  [PASS] blink timing ~1200ms
  [PASS] REG_WRITE/REG_READ GPIO_OUT1
  [PASS] modbus crc16
  [PASS] gpio_set_level rejects flash pin
selftest: 4/4 passed                      -> exit 0, 1505 ms
crash: writing to 0x60004014 through a raw pointer...
app trapped: out of bounds memory access  -> platform keeps running
```

## Three problems that only showed up on the device

| # | Symptom | Cause | Fix |
|---|---|---|---|
| 1 | `WASM module load failed: zero byte expected` | xcc emits `call_indirect` in the reference-types encoding, which was disabled in the runtime | `CONFIG_WAMR_ENABLE_REF_TYPES=y` |
| 2 | `LoadProhibited` while loading (boot loop) | **`os_realloc` bug in WAMR's ESP-IDF port**: it uses a hidden header for 8-byte alignment, but when realloc moves the block the data is copied from the old offset while the returned pointer uses a newly computed one → off by 4 bytes. Only on the device because the ESP32 heap is 4-byte aligned (a PC's 16-byte alignment hides it) | `pf_wasm` gives WAMR its own allocator (`Alloc_With_Allocator`): a size header + its own copy on realloc |
| 3 | `assert failed: pthread_self ... Failed to find current thread ID!` when an app starts | WAMR calls `pthread_self()`, which ESP-IDF supports only on threads made with `pthread_create` | the app runner is created as a pthread instead of a FreeRTOS task |

Debugging evidence: the serial backtrace decoded against an ELF rebuilt from the same commit
(`os_free` ← `wasm_runtime_free` ← `free_all_label_param_frame_offsets` ← `wasm_loader_prepare_bytecode` ← `pf_wasm_run`).

## Memory

| When | Free heap |
|---|---|
| Before loading an app (no Wi-Fi) | 235 KB |
| While an app runs | 107 KB → **one app uses about 128 KB** |
| After it ends | 235 KB (88 B leak — probably a first-run cache, to be confirmed with repeated runs) |

64 KB of the 128 KB is the WebAssembly memory minimum (1 page). With Wi-Fi on (about 60–70 KB) the headroom drops to the 30 KB range → to reduce before P5: compare the fast interpreter with classic, tune stack sizes.

## Development tool (tools/flasher)

Claude now installs and reads logs directly over USB instead of moving the SD card.

- Chrome on the Mac + Web Serial, `http://localhost:8765` (`~/development/cpx-flasher`)
- Writes only the CardputerIDE app partition and verifies it with MD5. The partition location is read from the log the firmware prints at boot, and before writing it checks again that an app image (0xE9) is at that location
- Lessons learned: esptool-js 0.7.1's `readFlash` gets no data on this USB-JTAG / opening the port with Web Serial raises RTS and leaves the chip held in reset → release DTR and RTS right after opening / macOS blocks terminal programs from the Downloads folder
- CardputerIDE partition 1088 KB, current firmware 1071 KB → 17 KB left. Going over needs one reinstall through the Launcher
