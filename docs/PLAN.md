# cardputer-elf-host 계획서

> 대상: M5Stack **Cardputer ADV** (ESP32-S3FN8, 8MB Flash, PSRAM 없음)
> 개발 PC: macOS · 편집기: nvim · 언어: C
> 작성: 2026-12-18 · 상태: v0.3

## 1. 목표

임베디드 기기 제어를 **실무 수준의 C로** 배운다. 학습은 편하게, 내용은 깊게 한다.

- **플랫폼 펌웨어**(이 저장소의 `firmware/`)는 학습 도구다. M5Launcher를 그대로 둔 채 Launcher로 한 번 설치한다. 사용자가 작성한 C 프로그램을 Wi‑Fi로 받아서 대신 실행해 준다.
- **학습 대상은 사용자가 작성하는 프로그램**(`lessons/`, `apps/`)이다. 프로그램은 ESP-IDF 드라이버 API와 데이터시트만 보고 기기를 처음 초기화부터 직접 제어한다. Python, Arduino, M5 라이브러리처럼 내부를 감추는 계층은 쓰지 않는다.
- 학습 흐름: `nvim` 작성 → `cpx run` 한 번 → 빌드·업로드·실행·로그 확인. 재설치나 케이블 연결 없이 반복한다.

### 역할 분담

| 담당 | 내용 |
|---|---|
| Claude | 플랫폼 펌웨어, Mac용 `cpx` 도구, 앱 템플릿, 레슨 과제와 참고 자료 |
| 사용자 | 플랫폼 설치(Launcher), 레슨 프로그램 작성, 실기 테스트, 로그·파형 확인 |

Claude는 실기가 없다. 그래서 플랫폼 릴리스마다 사용자가 설치해 보고 로그를 공유해 주면 그걸로 검증한다.

### 실무와의 관계

- **그대로 통하는 것**: 데이터시트 읽기, 버스 프로토콜(I2C/SPI/UART/I2S), 초기화 시퀀스, 레지스터 제어, 인터럽트, DMA, 타이밍, FreeRTOS, ESP-IDF 드라이버 API. 다른 MCU(STM32 등)로 옮겨가도 개념이 그대로 쓰인다.
- **다른 것**: 프로그램 실행 방식. 실무에서는 펌웨어 전체를 USB/JTAG로 굽고 GDB로 디버깅한다. 여기서는 학습 속도를 위해 플랫폼이 ELF로 대신 실행한다. 이 차이는 프로그램 코드 자체에는 영향이 없다.

## 2. 하드웨어

### 2.1 내장 부품 (Cardputer ADV)

| 기능 | 부품 | 연결 |
|---|---|---|
| LCD 240×135 | ST7789V2 | SPI: MOSI G35, SCK G36, CS G37, DC G34, RST G33, BL G38 |
| 내부 I2C 버스 | — | SDA G8, SCL G9 |
| 키보드 | TCA8418 | I2C 0x34, INT G11 |
| 오디오 코덱 | ES8311 | I2C 0x18, I2S SCLK G41 / LRCK G43 / DSDIN G42 / ASDOUT G46 |
| IMU | BMI270 | I2C 0x69 (SDO=High, P0 실측) |
| IR 송신 | IR LED | G44 |
| microSD | — | SPI: CLK G40, MOSI G14, MISO G39, CS G12 |
| 배터리 전압 | 분압 + ADC | G10 |
| G0 버튼 | — | GPIO0 (다운로드 모드 진입용, 부팅 후에는 입력으로 사용 가능) |
| RGB LED | — | 전원 G38(백라이트와 공유), 데이터 핀 **확인 필요** |

### 2.2 외부 확장 포트

| 포트 | 핀 | 비고 |
|---|---|---|
| Grove | G1, G2, 5V, GND | 아날로그, PWM, 1-wire |
| EXT 14P | SPI SCK G40 / MOSI G14 / MISO G39 / CS G5 | **SD카드와 같은 버스** |
| | I2C G8 / G9 | **내장 I2C 버스와 공유** |
| | UART TX G13 / RX G15 | GPS, RS485 등 |
| | G3, G4, G6 | 범용 GPIO |
| | 5VIN, 5VOUT, GND | 전원 |

- 신호 레벨은 3.3V. Grove 전원은 5V라서 5V 풀업 모듈은 연결 전에 확인한다.
- 서보, 릴레이, 모터는 별도 전원을 쓰고 GND만 공통으로 묶는다.

### 2.3 장비

| 장비 | 용도 | 우선순위 |
|---|---|---|
| 로직 애널라이저 (24MHz 8ch 저가형 + PulseView) | 버스 파형 확인 | **필수** |
| 점퍼선, 브레드보드, Grove↔듀폰 케이블, 멀티미터 | 외부 모듈 연결, 전압 확인 | 필수 |
| 레벨 시프터, 외부 5V 전원 | 5V 모듈, 액추에이터 | 모듈에 따라 |

## 3. 플랫폼 설계 (Claude 담당)

### 3.1 동작 흐름

```
전원 ON → M5Launcher → 플랫폼 부팅 → Wi‑Fi 접속 → 대기 화면 (IP, 상태, 최근 결과)
                                                        │
Mac: cpx run lesson03  ── 빌드 → 업로드 ──────────────────▶ 앱 실행 (하드웨어를 앱에 넘김)
     로그 실시간 출력  ◀─────────────────────────────────── printf / ESP_LOG
                                                        │
                       앱 종료(return) 또는 cpx stop 또는 G0 버튼
                                                        ▼
                                      정리 검사 → 대기 화면 (실패 시 재부팅)
```

### 3.2 하드웨어 넘겨주기 — 플랫폼의 핵심 기능

학습자가 초기화부터 직접 해야 실무와 같다. 그래서 플랫폼은 앱이 실행되는 동안 **주변장치에서 손을 뗀다.**

- 앱은 사용할 자원을 선언한다: `PF_CLAIM(PF_I2C_INT | PF_LCD)`
- 선언된 자원은 플랫폼이 드라이버를 해제하고 핀을 초기 상태로 돌려놓은 뒤 앱에 넘긴다. 앱은 `i2c_new_master_bus()`부터 직접 호출한다.
- 선언하지 않은 자원은 플랫폼이 계속 관리하고, 앱은 **보조 함수**로만 쓴다. 예를 들어 I2C를 공부하는 레슨에서 결과를 화면에 찍고 싶으면 `pf_lcd_printf()`를 쓴다.
- 플랫폼이 끝까지 쥐고 있는 것: Wi‑Fi, USB 콘솔, G0 강제 종료 버튼.

### 3.3 앱 생명주기와 안전장치

| 상황 | 플랫폼 동작 |
|---|---|
| 앱이 `main()`에서 return | 정리 검사 후 대기 화면 |
| `cpx stop` 또는 G0 버튼 | `pf_should_stop()`을 true로. 3초 안에 안 끝나면 재부팅 |
| 정리 검사 실패 (드라이버 미해제, 힙 누수, ISR 남음) | 무엇이 남았는지 로그로 알려주고 재부팅 |
| 크래시 (패닉) | 재부팅 후 크래시 위치(PC, 백트레이스)를 보관했다가 Mac으로 전달, `cpx`가 소스 줄 번호로 변환 시도 |
| 무한 루프로 응답 없음 | 태스크 워치독이 감지 → 재부팅 → 원인 보고 |

드라이버를 쓰고 나서 `*_del()`로 반납하는 습관은 실무에서도 중요하다. 정리 검사는 이 습관을 강제하는 장치다.

### 3.4 앱이 쓸 수 있는 API

| 구분 | 내용 |
|---|---|
| ESP-IDF 드라이버 | `driver/gpio`, `i2c_master`, `spi_master`, `rmt_tx`, `i2s_std`, `ledc`, `gptimer`, `uart`, `adc_oneshot` 등 |
| 시스템 | FreeRTOS 공개 API(태스크, 큐, 세마포어, 이벤트 그룹), `esp_timer`, `esp_log`, libc 일부 |
| 레지스터 직접 접근 | `REG_READ/REG_WRITE`, `soc/*_reg.h` — 주소 매크로라 별도 export가 필요 없음 |
| 플랫폼 보조 함수 (`pf_*`) | `PF_CLAIM`, `pf_should_stop`, `pf_lcd_printf`, `pf_kbd_get`, `pf_board_pin()` |

export는 `elf_loader`의 `ESP_ELFSYM_EXPORT` 테이블로 한다. 레슨에 필요한 API가 빠져 있으면 플랫폼에 추가한다.

### 3.5 Mac 도구 `cpx`

```
cpx new lesson03          # 템플릿으로 새 앱 생성
cpx run lesson03          # 빌드 → 업로드 → 실행 → 로그 스트리밍 (Ctrl-C = stop)
cpx stop | cpx log | cpx ls
cpx crash                 # 마지막 크래시를 소스 위치로 변환
```

### 3.6 플랫폼 내부 구조

```
firmware/components/
├─ pf_board/      # 핀맵, 자원 소유권 관리(claim/release)
├─ pf_ui/         # 대기 화면, pf_lcd_printf, pf_kbd_get (플랫폼 소유 시)
├─ pf_net/        # Wi‑Fi, mDNS(cardputer.local), HTTP 업로드·실행·로그
├─ pf_loader/     # elf_loader, 심볼 export 테이블, 앱 태스크
└─ pf_guard/      # 정리 검사, 워치독, 크래시 보관
```

플랫폼 내부 드라이버(화면, 키보드)는 빨리 만들기 위해 참고 라이브러리를 써도 된다. 학습 대상이 아니기 때문이다.

### 3.7 메모리 (PSRAM 없음)

- ELF 앱은 내부 SRAM에 올라간다. Wi‑Fi를 켠 상태에서 남는 힙을 P1에서 재고 앱 크기 상한을 정한다.
- 힙 코드 실행에 메모리 보호 설정 변경이 필요할 수 있다 (P1에서 확인).
- 레슨 앱은 작게 유지된다. 그래서 대부분 문제가 없을 것으로 예상한다.

## 4. 학습 커리큘럼 (사용자 담당)

각 레슨은 `lessons/Lxx/`에 과제 설명(`README.md`), 읽을 데이터시트 섹션, 빈칸이 있는 시작 코드를 둔다. 정답 코드는 기본으로 제공하지 않고, 막히면 힌트를 요청한다. 검증은 로그와 로직 애널라이저 파형으로 한다.

| 레슨 | 주제 | 배우는 것 | 확인 방법 |
|---|---|---|---|
| L01 | GPIO | 핀 설정, IO MUX와 GPIO 매트릭스, `gpio` 드라이버와 레지스터(`GPIO_OUT_W1TS_REG`) 직접 쓰기 비교 | 백라이트 깜빡임, 두 방식의 토글 속도 파형 비교 |
| L02 | 타이머·인터럽트 | `gptimer`, ISR 작성 규칙, ISR→태스크 통지, 버튼 디바운스 | ISR 지연 시간 측정 |
| L03 | I2C 기초 | 버스 초기화, START/ACK/NACK, 반복 START, 주소 스캔, 칩 ID 레지스터 읽기 | 0x18/0x34/0x69 응답, 파형 해석 |
| L04 | 키보드 (TCA8418) | 레지스터 맵, 키 매트릭스 설정, INT 핀, 이벤트 FIFO | 키 입력이 이벤트로 출력됨 |
| L05 | LCD (ST7789) | SPI 설정, 초기화 명령 시퀀스, 135×240 창 오프셋, DC 핀, DMA 전송 | 화면 채우기, 비트맵 폰트 출력, 속도 측정 |
| L06 | PWM (LEDC) | 주파수·분해능·듀티 계산 | 백라이트 밝기 조절, 파형 듀티 확인 |
| L07 | 적외선 (RMT) | NEC 프로토콜 프레임, 38kHz 캐리어, RMT 인코더 | 실제 TV 제어 |
| L08 | 오디오 (I2S + ES8311) | 클럭 트리(MCLK/BCLK/LRCK), 코덱 레지스터 초기화, DMA 버퍼 | 사인파·WAV 재생, 마이크 녹음 |
| L09 | IMU (BMI270) | 설정 블롭 업로드라는 까다로운 초기화, FIFO, 인터럽트 | 기울기 실시간 표시 |
| L10 | ADC | 캘리브레이션, 분압 계산, 노이즈 필터 | 멀티미터 값과 비교 |
| L11 | FreeRTOS 설계 | 태스크 분리, 큐, 뮤텍스, 우선순위 | 키보드+LCD+IMU를 합친 미니 앱 |
| L12 | 외부 I2C 센서 | 공유 버스에 장치 추가, CRC, 버스 복구 | 데이터시트만으로 드라이버 작성 |
| L13 | 액추에이터 | 서보 PWM, WS2812(RMT 타이밍), 릴레이 | 실제 구동 |
| L14 | UART 장치 | 이벤트 큐, 링 버퍼, GPS NMEA 또는 Modbus RTU(CRC16) | 연속 수신 중 데이터 유실 없음 |
| L15 | 외부 SPI 장치 | SD와 버스 공유, CS 관리 | 동시 동작 |

L12 이후는 보유 모듈에 맞춰 확정한다.

## 5. 플랫폼 개발 마일스톤 (Claude 담당)

| # | 내용 | 사용자 확인 |
|---|---|---|
| P0 | 빈 플랫폼: Launcher로 설치, 대기 화면, 부팅 로그 | Launcher 설치 후 화면·로그 확인, 앱 파티션 크기 확인 |
| **P1** | **ELF 실행 검증 (진행 여부 판단)**: SD의 hello ELF 실행, 남는 힙 측정 | 실행 로그 공유 |
| P2 | Wi‑Fi + HTTP + `cpx run` | Mac에서 `cpx run hello` 동작 |
| P3 | 자원 넘겨주기(`PF_CLAIM`), 정리 검사, G0 종료, 크래시 보고 | L01~L03 시작 코드로 확인 |
| P4 | 보조 함수(`pf_lcd_printf`, `pf_kbd_get`), 레슨 L01~L05 자료 | 레슨 진행 |
| P5 | 레슨 L06 이후 자료, 필요한 API export 추가 | 레슨 진행 |

P1이 실패하면 로더를 WAMR(WebAssembly)로 바꾼다. 이 경우 앱은 wasm으로 컴파일되고, 드라이버 API는 플랫폼이 래퍼로 연결한다. 학습 내용은 거의 같지만 레지스터 직접 접근은 막힌다.

사용자는 P0과 동시에 M0(환경 준비)를 진행한다:
1. macOS에 ESP-IDF v5.5 설치, nvim + clangd 연동
2. 로직 애널라이저 구매, PulseView 설치
3. (선택) 플래시 전체 백업

## 6. 배포 규칙 — Launcher 보존

- **`idf.py flash` 금지.** 부트로더와 파티션 테이블을 덮어써서 Launcher가 지워진다.
- 플랫폼 업데이트: 앱 전용 `.bin` → SD카드 → Launcher 설치.
- 레슨 프로그램: `cpx run`으로 무선 실행. 설치가 필요 없다.
- 자체 데이터 파티션은 만들지 않고 NVS에도 쓰지 않는다 (Launcher와 공유하는 영역). 앱과 설정(Wi‑Fi 등)은 모두 SD카드 `cpx/`에 둔다.
- 작업 전 플래시 백업: `esptool.py read_flash 0 0x800000 backup.bin`

## 7. 리스크

| 리스크 | 대응 |
|---|---|
| PSRAM 없음 → ELF 공간 부족 | P1 실측, 앱 크기 상한, 안 되면 WAMR |
| 앱 버그인지 플랫폼 버그인지 헷갈림 | 플랫폼은 매 실행 전후 상태를 로그로 남김, 같은 앱을 깨끗한 재부팅 후 다시 실행하는 `cpx run --fresh` |
| 앱이 ISR이나 드라이버를 해제하지 않고 종료 | 정리 검사 → 원인 보고 → 재부팅 |
| ELF 앱은 GDB로 따라가기 어려움 | 로그, 크래시 주소 변환, 로직 애널라이저로 디버깅 (실무에서도 흔한 방식) |
| Claude가 실기 없이 플랫폼 개발 | 기능을 작게 나눠 릴리스, 사용자 로그로 검증 |
| 5V 모듈로 인한 핀 손상 | 연결 전 회로 확인, 레벨 시프터 |

## 8. 결정 사항

- 플랫폼은 학습 도구, 학습 대상은 사용자 프로그램
- 사용자 프로그램은 C + ESP-IDF 드라이버 API + 데이터시트, 고수준 라이브러리 미사용
- 앱이 쓰는 주변장치는 플랫폼이 넘겨주고, 앱이 초기화부터 직접 한다
- ESP-IDF v5.5.x, ADV 전용

## 9. 열린 질문

- 보유한 외부 모듈의 정확한 모델명 (L12 이후 확정용)
- RGB LED 데이터 핀
- ~~Launcher 앱 파티션 크기~~ → 앱 크기에 맞춰 새로 만듦 (P0 실측: 320K @0x170000)

## 참고 자료

- Cardputer-Adv 문서: https://docs.m5stack.com/en/core/Cardputer-Adv
- ESP32-S3 Technical Reference Manual, ESP-IDF 프로그래밍 가이드 (Espressif 공식 사이트)
- 데이터시트: TCA8418 (TI), ST7789V2 (Sitronix), ES8311 (Everest Semi), BMI270 (Bosch)
- espressif/elf_loader: https://components.espressif.com/components/espressif/elf_loader
- M5Launcher: https://github.com/bmorcelli/Launcher
- WAMR (대안 로더): https://components.espressif.com/components/espressif/wasm-micro-runtime
