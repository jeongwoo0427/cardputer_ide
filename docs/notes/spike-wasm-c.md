# Spike: compiling C → WebAssembly in the browser (2026-12-19)

Goal: check whether C apps can be built from a tablet browser alone, with code shaped like ESP-IDF.

## Method

- Compiler: `wcc` from [tyfkda/xcc](https://github.com/tyfkda/xcc) (MIT) — emits WebAssembly directly from C
- Compile `wcc` with itself to get a **WebAssembly build of the compiler (cc.wasm)**, run with Node.js WASI instead of a browser
- App code: `spikes/wasm-c/main.c` — lesson-level code using ESP-IDF-style headers (`driver/gpio.h`, `driver/i2c_master.h`, `freertos/task.h`, `soc/soc.h`)
- Device functions are left undefined as imports with `-Wl,--allow-undefined` → at run time fake implementations (`run_stub.mjs`) are linked to see the calls

## Results

| Item | Result |
|---|---|
| Browser compiler size | **cc.wasm 349 KB (122 KB gzipped)** — headers + libc bundle 39 KB gzipped |
| Compile time | one lesson file **about 30 ms** (Node, x86 server) |
| App size | 12.9 KB (libc linked, including printf) |
| C syntax | structs, unions, bit fields, enums, function pointers, designated initializers (nested too), volatile, 64-bit integers, float/double printf, static tables — all fine |
| Computation | Modbus CRC16 `0xCDC5` (correct), bit operations and floating point fine |
| Linking device functions | `env.gpio_set_level`, `env.i2c_master_transmit_receive`, `env.vTaskDelay`, `env.cide_reg_write` etc. are **imported under their ESP-IDF names** |
| Passing structs | `gpio_config_t` and `i2c_master_bus_config_t` passed by pointer and read field by field on the host (needs conversion from the wasm32 layout) |
| printf, argv | handled by WASI (`fd_write`, `args_get`) → the platform needs only part of WASI |

## Findings

- Register access keeps the ESP-IDF code shape by providing `REG_READ/REG_WRITE` as platform functions
- When the platform receives a struct it must read the wasm32 layout (4-byte pointers, 8-byte-aligned uint64) and move it into the real ESP-IDF struct
- `__FILE__` holds the IDE's virtual path (handy for error messages)
- Still to check: ① running WAMR on the Cardputer + memory use ② compiling in real tablet browsers (iPad Safari, Android Chrome)
