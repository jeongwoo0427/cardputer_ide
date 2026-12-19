# macOS development setup (M0)

## 1. Basic tools

```sh
xcode-select --install
brew install cmake ninja dfu-util python3
```

## 2. Install ESP-IDF v5.5.7

```sh
mkdir -p ~/esp && cd ~/esp
git clone -b v5.5.7 --recursive https://github.com/espressif/esp-idf.git
cd esp-idf
./install.sh esp32s3
```

Add a shortcut to `~/.zshrc`:

```sh
alias get_idf='. $HOME/esp/esp-idf/export.sh'
```

Running `get_idf` in a new terminal makes `idf.py` and `esptool.py` available.

## 3. Check the build

```sh
git clone https://github.com/jeongwoo0427/cardputer_ide.git
cd cardputer_ide/firmware
get_idf
idf.py set-target esp32s3     # once
idf.py build
```

Output: `firmware/build/cardputer_ide.bin` (the app image; see the README for installing it)

> Before 0.9 this was installed through M5Launcher and `idf.py flash` was off limits because it overwrote the Launcher. Since 0.9 CardputerIDE owns the whole flash: use the install page or `tools/install/flash-usb.command`.

## 4. nvim + clangd

After one `idf.py build`, `firmware/build/compile_commands.json` exists. The repo's `firmware/.clangd` points to it and drops GCC-only flags clangd doesn't know.

- Enable clangd in your nvim LSP config for go-to-definition, completion and diagnostics in C files under `firmware/`.
- If warnings about missing standard headers remain, use Espressif's clang:
  `python $IDF_PATH/tools/idf_tools.py install esp-clang`, then point nvim's clangd path to `~/.espressif/tools/esp-clang/*/esp-clang/bin/clangd`.

## 5. Flash backup (optional)

Useful if the Cardputer holds other firmware you want to keep.

1. **Hold the G0 button** on the Cardputer while plugging in USB-C (download mode).
2. Run `get_idf`, then `tools/backup.sh` from the repo root (about 2 minutes).
3. Unplug and replug the cable to boot normally.

Backups go to `backups/` and are not committed to git. How to restore is in the comment at the top of the script.

## 6. Serial log

```sh
cd firmware && get_idf
idf.py -p /dev/cu.usbmodem* monitor     # quit: Ctrl-]
```

Run it inside `firmware/` so crash addresses are translated to source lines. Opening the monitor may reset the device. Note that since 0.9 the USB port is a network by default; pick Settings → "Reboot for flashing (USB serial)" on the Cardputer to get the serial port.
