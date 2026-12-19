# 검증 실험: 브라우저에서 C → WebAssembly 컴파일 (2026-12-19)

목표: 태블릿 브라우저만으로 C 앱을 빌드할 수 있는지, ESP-IDF와 같은 모양의 코드를 쓸 수 있는지 확인.

## 방법

- 컴파일러: [tyfkda/xcc](https://github.com/tyfkda/xcc) (MIT)의 `wcc` — C를 WebAssembly로 바로 출력
- `wcc`를 자기 자신으로 컴파일해 **WebAssembly판 컴파일러(cc.wasm)** 를 만들고, 브라우저 대신 Node.js의 WASI로 실행
- 앱 코드: `spikes/wasm-c/main.c` — ESP-IDF 스타일 헤더(`driver/gpio.h`, `driver/i2c_master.h`, `freertos/task.h`, `soc/soc.h`)를 쓰는 레슨 수준 코드
- 기기 함수는 정의하지 않고 `-Wl,--allow-undefined`로 import로 남김 → 실행 시 가짜 구현(`run_stub.mjs`)을 연결해 호출 내용 확인

## 결과

| 항목 | 결과 |
|---|---|
| 브라우저용 컴파일러 크기 | **cc.wasm 349KB (gzip 122KB)** — 헤더+libc 묶음 gzip 39KB |
| 컴파일 시간 | 레슨 코드 1개 **약 30ms** (Node, x86 서버 기준) |
| 앱 크기 | 12.9KB (printf 포함 libc 링크) |
| C 문법 | 구조체, 공용체, 비트필드, enum, 함수 포인터, 지정 초기화(중첩 포함), volatile, 64비트 정수, float/double printf, static 테이블 — 모두 정상 |
| 계산 결과 | Modbus CRC16 `0xCDC5` (정답), 비트 연산·부동소수점 정상 |
| 기기 함수 연결 | `env.gpio_set_level`, `env.i2c_master_transmit_receive`, `env.vTaskDelay`, `env.cide_reg_write` 등 **ESP-IDF 이름 그대로 import** 됨 |
| 구조체 전달 | `gpio_config_t`, `i2c_master_bus_config_t`를 포인터로 넘겨 호스트에서 필드 읽기 성공 (wasm32 레이아웃 기준으로 변환 필요) |
| printf, argv | WASI(`fd_write`, `args_get`)로 처리 → 플랫폼에서 WASI 일부만 구현하면 됨 |

## 알게 된 점

- 레지스터 접근은 `REG_READ/REG_WRITE`를 플랫폼 함수로 제공하는 방식으로 ESP-IDF와 같은 코드 모양 유지 가능
- 플랫폼이 구조체를 받을 때 wasm32 레이아웃(포인터 4바이트, uint64 8바이트 정렬)으로 읽어 ESP-IDF 실제 구조체로 옮겨야 함
- `__FILE__`에 IDE의 가상 경로가 들어감 (에러 메시지용으로 오히려 유용)
- 남은 확인: ① 카드퓨터에서 WAMR 실행 + 메모리 사용량 ② 실제 태블릿 브라우저(iPad Safari, 안드로이드 Chrome)에서 컴파일
