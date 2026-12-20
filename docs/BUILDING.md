# Building from source

Most people only need the [install page](https://jeongwoo0427.github.io/cardputer_ide/). This page is for building the firmware and the web IDE yourself (macOS or Linux).

## Requirements

- [ESP-IDF v5.5](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/get-started/) for the ESP32-S3:

  ```sh
  mkdir -p ~/esp && cd ~/esp
  git clone -b v5.5.7 --recursive https://github.com/espressif/esp-idf.git
  cd esp-idf && ./install.sh esp32s3
  ```

- Node.js 18 or later
- [xcc](https://github.com/tyfkda/xcc), for the browser compiler: `git clone https://github.com/tyfkda/xcc ~/xcc && make -C ~/xcc wcc-gen2`
- For the Python live check only: [wasi-sdk](https://github.com/WebAssembly/wasi-sdk) and a MicroPython checkout (see `tools/build-pycheck.sh`)

## Firmware

```sh
. ~/esp/esp-idf/export.sh
cd firmware
idf.py set-target esp32s3      # once
idf.py build
```

Flashing over USB: power the Cardputer off, hold **G0** while plugging in the cable (download mode), then

```sh
idf.py -p <port> flash
```

If the USB port is in network mode, choose **Settings → Reboot for flashing (USB serial)** on the Cardputer first. Serial log: `idf.py -p <port> monitor` (run it inside `firmware/` so crash addresses resolve to source lines).

## Web IDE

```sh
cd web
npm install
node build.mjs                 # -> web/dist/*.gz
node deploy.mjs                # copies them to CardputerIDE/www on the Cardputer (CIDE_HOST=<ip>)
```

`build.mjs` also packs the compiler, the SDK headers (`sdk/c/include`), the Python stubs (`sdk/python`) and the tutorials (`web/tutorials`).

## Generated sources

| What | Script |
|---|---|
| MicroPython embed sources (`firmware/components/pf_python/micropython_embed`) | `tools/gen-micropython.sh` |
| Python checker for the IDE (`web/assets/pycheck.wasm`, `web/src/pymodules.js`) | `tools/build-pycheck.sh` |
| UI font and icons | `tools/gen-font.py`, `tools/gen-icons.py` |

## Releases

`tools/release.sh` builds the firmware and the web IDE and publishes the install page and update files to GitHub Pages (`gh-pages`).

## Editor support

After one `idf.py build`, `firmware/build/compile_commands.json` exists and `firmware/.clangd` points clangd at it (go to definition, completion and diagnostics in any editor with clangd). For fewer warnings about GCC-only flags, Espressif's clangd: `python $IDF_PATH/tools/idf_tools.py install esp-clang`.

## Flash backup

`tools/backup.sh [port]` reads the whole 8 MB flash into `backups/` (not committed), in download mode. Restore with `esptool.py --chip esp32s3 -p <port> write_flash 0 <file>`.
