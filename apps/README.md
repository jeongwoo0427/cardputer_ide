# Apps

One app = one file on the SD card: `CardputerIDE/apps/<name>.wasm` or `.elf`. If both exist, `.wasm` wins.

- **C (WebAssembly)**: a single `apps/<name>/main.c`, using the ESP-IDF-style headers in `sdk/c/include`. `tools/wasmcc <name>` → `build/<name>.wasm` (the web IDE runs the same compiler in the browser)
- **C (native ELF)**: an ESP-IDF project. `cide build <name>` → `build/<name>.app.elf`

| App | What |
|---|---|
| `_template/` | the template that `cide new <name>` copies |
| `selftest/` | P3 self-test (WebAssembly): GPIO, registers, timing, CRC checks |
| `crash/` | P3: checks that writing registers through a pointer stops only the app (WebAssembly) |
| `hello/` | P1 check (ELF). Prints its arguments, reads the heap, blinks the backlight (G38) 3 times, returns 42 from `main()` |

## Rules

- `sdkconfig.defaults` settings such as the tick rate must match the platform (`pdMS_TO_TICKS`, for example, is computed at compile time).
- Apps can only call functions the platform exports: the symbol table in `firmware/components/pf_loader/pf_loader.c` and elf_loader's default libc table.
- Using a function that isn't exported fails at load time. Add it to the platform if you need it.
