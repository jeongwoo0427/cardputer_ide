# Web IDE (P6)

A C app development environment that the Cardputer serves straight from `CardputerIDE/www` on its SD card. One browser does it all: edit → compile → upload → run → read the output.

- Editor: CodeMirror 6, C highlighting, Vim keys (checkbox, `:w` saves)
- Compiler: xcc (`cc.wasm`) runs in a browser Web Worker. The file system lives in memory (`src/wasi.js`, which implements only 14 WASI functions)
- Calling a function the device doesn't have is reported as an error before upload (`DEVICE_IMPORTS` in `src/compiler.js` — keep it in sync with `pf_wasm.c`)
- Sources: `CardputerIDE/src/<app>/main.c`, executables: `CardputerIDE/apps/<app>.wasm`

| Keys | Action |
|---|---|
| Ctrl/⌘+S, Vim `:w` | save |
| Ctrl/⌘+B, Vim `:make` | build (errors are shown on their lines) |
| Ctrl/⌘+Enter | save → build → upload → run |

## Build and install

```sh
git clone https://github.com/tyfkda/xcc ~/xcc && make -C ~/xcc wcc-gen2   # cc.wasm, once
cd web
npm install
node build.mjs            # -> dist/*.gz (about 380 KB in total)
node deploy.mjs           # copies to CardputerIDE/www on the device's SD card (CIDE_HOST=<ip> works)
```

`http://cardputer-ide.local/` opens the IDE, `/wifi` the Wi-Fi setup. Without the IDE files, `/` shows the Wi-Fi setup too.

## Settings and keys (0.9)

Settings live on the SD card in `CardputerIDE/ide/settings.json` (Settings page: ⌘, ; JSON: "Preferences: Open settings.json").

```json
{
  "vim": true, "fontSize": 13.5, "tabSize": 4, "wordWrap": false,
  "readOnly": ["CardputerIDE/www", "CardputerIDE/cardputer_ide.bin", "CardputerIDE/apps"],
  "keybindings": { "app.build": ["ctrl+shift+k"] }
}
```

- `readOnly`: shown dimmed at the bottom of their folder; editing, renaming, moving or deleting asks once more.
- `keybindings`: command id → keys (replaces the defaults for that command). `mod` = ⌘ on macOS, Ctrl elsewhere;
  `"ctrl+w h"` is a two-key chord. Record keys on the Settings page (✎ / ＋), reset with ↺.

Defaults (⌘ = mod):

| Keys | Action |
|---|---|
| ⌘↵ / F5 | build & run · ⌘⇧↵ run without building · ⇧F5 / ⌘. stop · ⌘⇧F5 restart |
| ⌘B | build to `CardputerIDE/apps` (also converts `src/<app>/icon.png` → `CardputerIDE/apps/<app>.icon`) |
| ⇧⌥F | format document (C: re-indent; all: tabs→spaces, trailing spaces) · ⌘/ comment · ⌃G go to line |
| ⌘P / ⌘⇧P / F1 | quick open / commands · ⌘, settings · ⌘K ⌘S shortcuts |
| ⌘J panel · ⌘⇧E explorer · ⌘⌥B side bar · ⌘= / ⌘- font size · ⌥Z word wrap |
| vim mode | ⌃h explorer · ⌃l editor · ⌃j panel · ⌃k back up (also ⌃w h/j/k/l) · ⇧H / ⇧L previous / next tab · ⇧T close tab · `gt` `gT` · `:w :wa :make :run :stop :format :q` |
| explorer focused | j/k move · l/Enter/o open · h close · Tab open keep focus · a new (end with `/` = folder) · r rename · d delete · y / ⇧Y copy name / path · ⇧R refresh · ⇧W collapse · gg / ⇧G · ⇧Enter run app · q back to editor |
| panel focused | j/k · Enter open problem · ] / [ next / previous tab · c clear · q close |

## Live check (0.11.11)

Errors are marked while you type (0.7 s after typing stops), all in the browser's compiler worker; the Cardputer does no work (a header a C file includes is read from it once).

- **C**: the browser compiler (xcc) compiles the open file on its own (`-c`). A file with `main` that is the app's only `.c` is also linked, so calls the device doesn't have (`fopen`, ...) are marked too. A missing `;` is put at the end of the line that needs it.
- **Python**: `pycheck.wasm` is the firmware's own MicroPython (same generated sources and `mpconfigport.h`) built as a compile-only WASI program by `tools/build-pycheck.sh` (wasi-sdk 25). It gives the same `SyntaxError` the device would, and nothing runs. Imports that are neither a device module (`web/src/pymodules.js`, generated from the firmware) nor a `.py` next to the file get a warning.
- Builds of Python apps use the same check and stop on a syntax error.
- Settings > Editor > Live check turns it off.

## Settings dialog (0.9.3)

The gear at the bottom left opens one dialog for everything (⌘, ; the moon/sun button above it switches dark / light / system):

| Tab | What |
|---|---|
| Editor | theme, live check, auto save, vim, font size, tab size, word wrap |
| Keyboard Shortcuts | every command; record keys, reset |
| Files | read-only list (`readOnly` in settings.json) |
| Display & Power | Cardputer brightness (live preview), dimmed brightness, dim / screen off / deep sleep after (default 1 min / 10 min / 1 h, the same on battery and USB). Activity = keys or IDE actions (save, build, run, upload, settings); no deep sleep while WebIDE runs on the Cardputer (it stops after 30 min without activity) |
| Network | mode (Wi-Fi / Off; the hotspot is started from the Cardputer's WebIDE screen and lasts one session), Wi-Fi status, saved networks (connect / forget), scan + join, USB port mode |
| Password | set / change / remove the web password, sign out |
| Device & Updates | firmware, battery, check for updates, install from file, reboot, reboot for flashing |

Device API behind it: `GET/PUT /device`, `POST /device/preview|password|sleep`, `/wifi/status|scan|join|forget`.
