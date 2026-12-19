# 웹 IDE (P6)

카드퓨터가 SD카드 `CardputerIDE/www`에서 직접 서빙하는 C 앱 개발 환경. 브라우저 하나로 편집 → 컴파일 → 업로드 → 실행 → 출력 확인까지 한다.

- 에디터: CodeMirror 6, C 문법 강조, Vim 키 (체크박스, `:w` 저장)
- 컴파일: 브라우저 Web Worker에서 xcc(`cc.wasm`)를 실행. 파일 시스템은 메모리(`src/wasi.js`, WASI 14개 함수만 구현)
- 기기에 없는 함수를 부르면 업로드 전에 오류로 표시 (`src/compiler.js`의 `DEVICE_IMPORTS` — `pf_wasm.c`와 같이 고칠 것)
- 소스: `CardputerIDE/src/<앱>/main.c`, 실행 파일: `CardputerIDE/apps/<앱>.wasm`

| 키 | 동작 |
|---|---|
| Ctrl/⌘+S, Vim `:w` | 저장 |
| Ctrl/⌘+B, Vim `:make` | 빌드 (오류는 해당 줄에 표시) |
| Ctrl/⌘+Enter | 저장 → 빌드 → 업로드 → 실행 |

## 빌드와 설치

```sh
git clone https://github.com/tyfkda/xcc ~/xcc && make -C ~/xcc wcc-gen2   # cc.wasm, 처음 한 번
cd web
npm install
node build.mjs            # -> dist/*.gz (총 약 380KB)
node deploy.mjs           # 기기 SD카드 CardputerIDE/www에 복사 (CIDE_HOST=<ip> 가능)
```

`http://cardputer.local/`을 열면 IDE, `/wifi`는 Wi‑Fi 설정. IDE 파일이 없으면 `/`도 Wi‑Fi 설정을 보여 준다.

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

## Settings dialog (0.9.3)

The gear at the bottom left opens one dialog for everything (⌘, ; the moon/sun button above it switches dark / light / system):

| Tab | What |
|---|---|
| Editor | theme, vim, font size, tab size, word wrap |
| Keyboard Shortcuts | every command; record keys, reset |
| Files | read-only list (`readOnly` in settings.json) |
| Display & Power | Cardputer brightness (live preview), dimmed brightness, dim / screen off / deep sleep after (default 2 / 10 / 30 min). Activity = keys or IDE actions (save, build, run, upload, settings); no deep sleep while the IDE is open in a visible tab or a USB host is connected |
| Wi-Fi & Network | status, saved networks (connect / forget), scan + join, auto hotspot, USB port mode |
| Password | set / change / remove the web password, sign out |
| Device & Updates | firmware, battery, check for updates, install from file, reboot, reboot for flashing |

Device API behind it: `GET/PUT /device`, `POST /device/preview|password|sleep`, `/wifi/status|scan|join|forget`.
