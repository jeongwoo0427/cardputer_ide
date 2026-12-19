# P3 실기 결과 — WebAssembly 앱 실행 (2026-12-19)

**결과: 통과 (v0.4.4-p3).** 기기에서 직접 확인.

```
selftest: hello from WebAssembly, argc 3 argv[0] selftest
  blink took 1200 ms
  [PASS] blink timing ~1200ms
  [PASS] REG_WRITE/REG_READ GPIO_OUT1
  [PASS] modbus crc16
  [PASS] gpio_set_level rejects flash pin
selftest: 4/4 passed                      -> exit 0, 1505 ms
crash: writing to 0x60004014 through a raw pointer...
app trapped: out of bounds memory access  -> 플랫폼 정상 동작 유지
```

## 기기에서만 드러난 문제 3가지

| # | 증상 | 원인 | 수정 |
|---|---|---|---|
| 1 | `WASM module load failed: zero byte expected` | xcc가 `call_indirect`를 reference-types 인코딩으로 출력, 런타임에서 꺼져 있었음 | `CONFIG_WAMR_ENABLE_REF_TYPES=y` |
| 2 | 로드 중 `LoadProhibited` (재부팅 반복) | **WAMR ESP-IDF 포트의 `os_realloc` 버그**: 8바이트 정렬용 숨은 헤더를 쓰는데, realloc이 블록을 옮기면 데이터는 옛 오프셋에 복사되고 반환 포인터는 새로 계산한 오프셋 → 4바이트 어긋남. ESP32 힙은 4바이트 정렬이라 기기에서만 발생 (PC는 16바이트 정렬이라 재현 안 됨) | `pf_wasm`에서 WAMR에 자체 allocator 전달 (`Alloc_With_Allocator`): 크기 헤더 + 재할당 시 직접 복사 |
| 3 | 실행 시작 시 `assert failed: pthread_self ... Failed to find current thread ID!` | WAMR이 `pthread_self()`를 부르는데, ESP-IDF는 `pthread_create`로 만든 스레드에서만 지원 | 앱 실행기를 FreeRTOS 태스크 대신 pthread로 생성 |

디버깅 근거: 시리얼 백트레이스를 같은 커밋으로 다시 빌드한 ELF로 디코드
(`os_free` ← `wasm_runtime_free` ← `free_all_label_param_frame_offsets` ← `wasm_loader_prepare_bytecode` ← `pf_wasm_run`).

## 메모리

| 시점 | 남은 힙 |
|---|---|
| 앱 로드 전 (Wi‑Fi 없음) | 235 KB |
| 앱 실행 중 | 107 KB → **앱 1개가 약 128 KB 사용** |
| 종료 후 | 235 KB (누수 88 B — 첫 실행 캐시로 추정, 반복 실행으로 확인 예정) |

128 KB 중 64 KB는 WebAssembly 메모리 최소 단위(1 page). Wi‑Fi(약 60–70 KB)를 켜면 여유가 30 KB대로 줄어든다 → P5 전에 줄일 것: fast 인터프리터 → classic 비교, 스택 크기 조정.

## 개발 도구 (tools/flasher)

이제 SD카드를 옮기지 않고 Claude가 USB로 직접 설치·로그 확인을 한다.

- 맥 Chrome + Web Serial, `http://localhost:8765` (`~/development/cpx-flasher`)
- CardputerIDE 앱 파티션에만 쓰고 MD5로 검증. 파티션 위치는 펌웨어가 부팅 때 찍는 로그에서 읽고, 쓰기 전에 그 위치에 앱 이미지(0xE9)가 있는지 다시 확인
- 알게 된 점: esptool-js 0.7.1의 `readFlash`는 이 USB-JTAG에서 데이터가 오지 않음 / Web Serial로 포트를 열면 RTS가 올라가 칩이 리셋 상태로 멈춤 → 열자마자 DTR·RTS 해제 / macOS는 터미널 프로그램의 `다운로드` 폴더 접근을 막음
- CardputerIDE 파티션 크기 1088 KB, 현재 펌웨어 1071 KB → 여유 17 KB. 넘으면 Launcher로 한 번 재설치 필요
