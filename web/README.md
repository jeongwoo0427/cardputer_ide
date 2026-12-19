# 웹 IDE (P6)

카드퓨터가 SD카드 `cpx/www`에서 직접 서빙하는 C 앱 개발 환경. 브라우저 하나로 편집 → 컴파일 → 업로드 → 실행 → 출력 확인까지 한다.

- 에디터: CodeMirror 6, C 문법 강조, Vim 키 (체크박스, `:w` 저장)
- 컴파일: 브라우저 Web Worker에서 xcc(`cc.wasm`)를 실행. 파일 시스템은 메모리(`src/wasi.js`, WASI 14개 함수만 구현)
- 기기에 없는 함수를 부르면 업로드 전에 오류로 표시 (`src/compiler.js`의 `DEVICE_IMPORTS` — `pf_wasm.c`와 같이 고칠 것)
- 소스: `cpx/src/<앱>/main.c`, 실행 파일: `cpx/apps/<앱>.wasm`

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
node deploy.mjs           # 기기 SD카드 cpx/www에 복사 (CPX_HOST=<ip> 가능)
```

`http://cardputer.local/`을 열면 IDE, `/wifi`는 Wi‑Fi 설정. IDE 파일이 없으면 `/`도 Wi‑Fi 설정을 보여 준다.
