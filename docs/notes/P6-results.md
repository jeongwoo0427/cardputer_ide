# P6 실기 결과 — 웹 IDE v1 (2026-12-19)

기기: Cardputer ADV, 펌웨어 0.7.0-p6, 맥 브라우저(Chromium) → `http://cardputer.local/`

| 항목 | 결과 |
|---|---|
| IDE 첫 로딩 (캐시 없음) | 5.4 s: app.js 0.9 s, toolchain 0.5 s, 컴파일러 준비 2.8 s. 이후 ETag로 304 |
| 브라우저 컴파일 | hello 15 ms, blink 7–12 ms |
| 컴파일 오류 | 해당 줄에 빨간 표시 + 콘솔 `main.c:14: error: expression expected` |
| 저장·불러오기 | `CardputerIDE/src/<앱>/main.c` |
| 실행 → 실시간 출력 | blink: 백라이트 6번 토글, exit 0, 저장부터 종료까지 2.9 s |
| 중단 | 실행 중 Stop → 1 s 안에 `stopped` (`-ECANCELED`) |
| Wi‑Fi 켠 채 앱 실행 | ✅ (아래 수정 후) selftest 4/4, 실행 중 남은 힙 약 30 KB |

## 기기에서 드러난 문제

| 증상 | 원인 | 수정 |
|---|---|---|
| Wi‑Fi가 켜져 있으면 모든 앱이 `allocate linear memory failed` | 남은 힙 155 KB, 가장 큰 블록 110 KB. 모듈 로더의 작은 할당들이 큰 블록을 쪼개서 64 KB 연속 공간이 사라짐 | 로드 전에 선형 메모리 크기(페이지 수 × 64 KB + 4 KB)를 먼저 잡아 두고, instantiate 직전에 돌려줌 (`pf_wasm.c`) |

## 메모

- 실행 중 남은 힙이 30 KB대라 여유가 적다. 앱이 2페이지(128 KB) 이상을 요구하면 실패한다 → 오류 메시지에 필요한 크기와 가장 큰 블록을 표시.
- IDE 파일은 SD에 gzip으로만 둔다 (총 377 KB).
