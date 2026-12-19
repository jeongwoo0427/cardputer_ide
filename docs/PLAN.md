# CardputerIDE 계획서

> 대상: M5Stack **Cardputer ADV** (ESP32-S3FN8, 8MB Flash, PSRAM 없음)
> 작성: 2026-12-19 · 상태: **v0.4** (WebUI + 웹 IDE + C/Python 앱으로 방향 전환)

## 1. 목표와 사용 흐름

임베디드 기기 제어를 C(그리고 Python)로 배우는 학습 플랫폼. **맥북·iPad·안드로이드 태블릿 어디서든 브라우저만으로** 코딩 → 빌드 → 저장 → 실행까지 한다.

```
Cardputer 전원 ON → M5Launcher → CardputerIDE
   ├─ 저장된 Wi‑Fi에 자동 연결 (또는 메뉴에서 자체 핫스팟)
   ├─ WebUI 서버가 백그라운드에서 항상 실행
   └─ 기기 화면: Apps / WebUI / Wi‑Fi / Settings / About 메뉴 (키보드 조작)

노트북·태블릿 브라우저로 IP(또는 cardputer.local) 접속 → 웹 IDE
   ├─ 새 앱: 언어 선택 (C 또는 Python)
   ├─ 코딩 → [빌드] (C는 브라우저 안에서 컴파일) → [저장] → SD카드 CardputerIDE/apps
   └─ [실행] → 기기에서 바로 실행, 출력이 IDE 콘솔에 표시

저장된 앱은 기기의 Apps 메뉴에도 떠서 키보드로 실행할 수 있다.
```

### 왜 이 구조인가 (v0.3에서 바뀐 점)

- **태블릿 단독 빌드**가 필요하다. Xtensa용 clang을 브라우저에 올리는 방식은 81MB 이상이라 무겁다.
- 그래서 **C를 브라우저에서 WebAssembly로 컴파일**(xcc, 컴파일러 349KB)하고, 기기는 **WAMR**(Espressif 공식 WebAssembly 런타임)로 실행한다. 실험 결과는 `docs/notes/spike-wasm-c.md`.
- 앱이 쓰는 헤더와 함수 이름은 **ESP-IDF와 똑같이** 맞춘다 (`driver/gpio.h`, `i2c_master_transmit`, `vTaskDelay`, `REG_WRITE` …). 같은 소스를 맥에서 `cide`로 빌드하면 진짜 ESP-IDF ELF로도 돈다.
- **Python 앱**은 플랫폼에 내장한 MicroPython이 SD의 `.py`를 바로 실행한다. 빌드 과정이 없다.

### 앱 런타임 3종

| 런타임 | 앱 파일 | 만드는 곳 | 용도 |
|---|---|---|---|
| **C (WebAssembly)** | `<앱>.wasm` | 웹 IDE (모든 기기) | 기본 학습 경로 |
| **Python (MicroPython)** | `<앱>.py` | 웹 IDE (모든 기기) | 빠른 실험, Python 연습 |
| C (네이티브 ELF) | `<앱>.elf` | 맥 + ESP-IDF + `cide` | 속도·레지스터 직접 접근이 필요할 때, nvim 작업 |

### 실무와 다른 점 (C WebAssembly 모드)

- 레지스터를 포인터로 직접 못 쓴다 → `REG_READ/REG_WRITE`를 플랫폼이 대신 수행 (ESP-IDF와 같은 이름, 같은 코드 모양).
- 인터럽트 핸들러는 플랫폼 안에서 돌고, 앱은 큐로 이벤트를 받는다 (ISR → 태스크 위임, 실무 정석 패턴).
- 인터프리터라 네이티브보다 느리다 → µs 단위 타이밍은 RMT·SPI·LEDC 같은 주변장치에 맡긴다.
- 대신 **앱이 죽어도 플랫폼은 안 죽는다** (메모리 경계 검사).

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

## 3. 플랫폼 설계

### 3.1 기기 GUI (키보드 조작)

| 메뉴 | 내용 |
|---|---|
| **Apps** | SD `CardputerIDE/apps`의 앱 목록 (언어·크기 표시) → Enter 실행, 출력은 화면 콘솔. Esc/G0로 중단 |
| **WebUI** | 현재 접속 주소, 모드 전환: 같은 네트워크(STA) / 자체 핫스팟(AP). 핫스팟 접속 QR + IDE 주소 QR 표시 |
| **Wi‑Fi** | 주변 공유기 검색 → 선택 → 키보드로 비밀번호 입력 → 연결·저장. 저장된 네트워크 관리 |
| **Settings** | 부팅 시 자동 핫스팟(공유기 연결 실패 시), 고정 IP, 화면 밝기, 접근 토큰 |
| **About** | 버전, 메모리, I2C·SD 상태 |

### 3.2 네트워크와 WebUI

- 부팅하면 저장된 공유기 중 신호가 잡히는 곳에 자동 연결한다.
- 핫스팟: SSID `CardputerIDE-xxxx`, 기기마다 무작위 비밀번호. 화면에 QR로 표시. 접속하면 IDE가 자동으로 뜬다(캡티브 포털).
- 공유기 연결과 핫스팟은 동시에 켤 수 있다.
- WebUI 서버는 모든 경로에서 항상 백그라운드로 돈다. 주소: IP 또는 `cide.local`.
- **Wi‑Fi 비밀번호는 NVS의 `cide` 전용 네임스페이스**에 저장한다 (Launcher 데이터와 분리). 웹에서도 설정할 수 있다.
- USB는 웹 접속에 쓰지 않는다. USB는 JTAG 디버거와 로그(`idf.py monitor`) 용도로 남긴다.

### 3.3 웹 IDE (SD카드 `CardputerIDE/www`에서 제공)

- 에디터: CodeMirror 6 (가볍고 태블릿에서도 동작), Vim 키 설정 옵션
- 앱 만들기: **언어 선택 (C / Python)** → 템플릿 생성
- C 빌드: 브라우저 Web Worker 안에서 xcc(WebAssembly판)로 컴파일. 오류를 해당 줄에 표시
- 저장: 소스는 `CardputerIDE/src/<앱>/`, 실행 파일은 `CardputerIDE/apps/<앱>.wasm` 또는 `.py`
- 실행·중단 버튼, 출력 콘솔 (실시간)
- 옆 패널: 레슨 과제, 데이터시트 링크, 핀맵
- 하드웨어 패널: I2C 스캔, 메모리, 실행 중 앱 상태
- 컴파일러 파일은 브라우저에 저장(IndexedDB)해서 다음부터는 바로 시작

### 3.4 앱 API (C와 Python 공통 범위)

| 구분 | C (ESP-IDF와 같은 이름) | Python |
|---|---|---|
| GPIO | `gpio_config`, `gpio_set_level`, `gpio_get_level` | `gpio.config()`, `gpio.set_level()` … |
| I2C | `i2c_new_master_bus`, `i2c_master_bus_add_device`, `i2c_master_transmit_receive` … | `i2c` 모듈 |
| SPI·LEDC·RMT·UART·I2S·ADC | 레슨 진행에 맞춰 단계적으로 추가 | 같은 순서로 추가 |
| 시간 | `vTaskDelay`, `xTaskGetTickCount`, `esp_timer_get_time` | `time` |
| 레지스터 | `REG_READ`, `REG_WRITE`, `REG_SET_BIT` … (주변장치 주소만 허용) | `reg.read()`, `reg.write()` |
| 인터럽트 | 플랫폼 ISR → 앱 큐 (`cide_event_wait`) | 콜백 |
| 화면·키보드 | 넘겨받지 않은 경우 `pf_lcd_printf`, `pf_kbd_get` 보조 함수 | 같은 기능 |

하드웨어 넘겨주기(`PF_CLAIM`), 정리 검사, 강제 종료, 크래시 보고는 v0.3 설계를 그대로 유지한다.

### 3.5 컴포넌트 구조

```
firmware/components/
├─ pf_board/    핀맵, 버스, 자원 소유권
├─ pf_ui/       LCD, 키보드, 메뉴 화면
├─ pf_log/      로그 링버퍼 (IDE 콘솔로 전달)
├─ pf_net/      Wi‑Fi STA/AP, NVS 자격증명, mDNS, 캡티브 포털, HTTP/WebSocket
├─ pf_runner/   앱 실행 태스크, 정리 검사, 중단
├─ pf_wasm/     WAMR + ESP-IDF 이름의 네이티브 API + 최소 WASI
├─ pf_python/   MicroPython(embed 포트) + 같은 API
└─ pf_loader/   ELF 앱 (네이티브 모드, 기존)
web/            IDE 소스 (빌드 결과를 SD CardputerIDE/www에 복사)
sdk/            C 앱용 헤더 (ESP-IDF 모양), Python 스텁
```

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


> 레슨은 기본적으로 C WebAssembly 모드로 진행한다. 레지스터 직접 포인터 접근이나 ISR 직접 작성이 필요한 심화 과제는 네이티브 ELF 모드(맥 + `cide`)로 한다.

## 5. 마일스톤

| # | 내용 | 확인 방법 |
|---|---|---|
| P0~P1 | ✅ 플랫폼 부팅, 화면·I2C·SD 확인, ELF 앱 실행 | 완료 |
| P2 | 🔶 Wi‑Fi(임시 `wifi.txt`) + HTTP + `cide run` | 빌드만 완료, 실기 미확인 |
| P3 | ✅ WebAssembly 앱 실행 (WAMR) — [결과](notes/P3-results.md) | 완료 |
| P4 | 기기 GUI: 키보드 드라이버, 메뉴, Apps 목록·실행·중단 | 실기 |
| P5 | 🔶 네트워크: NVS 저장, 공유기 검색·키보드 입력, 핫스팟 + QR, 자동 연결, 캡티브 포털 — [테스트](P5-TEST.md), [결과](notes/P5-results.md) | 공유기 쪽 실기 완료, 핫스팟·캡티브 포털만 남음 |
| P6 | 🔶 웹 IDE v1: 앱 만들기(C), 브라우저 컴파일, 저장, 실행, 콘솔 — [결과](notes/P6-results.md) | 맥 ✅, iPad·안드로이드 남음 |
| P7 | Python 앱: MicroPython 내장, IDE에서 언어 선택, 같은 API | 실기 |
| P8 | API 확장 (I2C → LEDC → RMT → SPI → UART → I2S → ADC) + 레슨 자료 | 레슨 진행 |

## 6. 배포 규칙 — Launcher 보존

- **`idf.py flash` 금지.** 플랫폼은 앱 전용 `.bin`을 SD에 넣고 Launcher로 설치한다.
- 자체 데이터 파티션은 만들지 않는다. 앱·소스·IDE 파일은 SD카드 `CardputerIDE/`에 둔다.
- NVS는 `cide` 네임스페이스만 쓴다 (Wi‑Fi 자격증명, 설정).

## 7. 리스크

| 리스크 | 대응 |
|---|---|
| WAMR이 PSRAM 없는 메모리에서 부족 | P3에서 실측. 인터프리터 설정 최소화, 앱 메모리 한도 |
| iPad Safari·저사양 안드로이드에서 컴파일 실패 | P6 초기에 실기 확인 (컴파일러 349KB라 가능성 높음) |
| xcc가 개인 프로젝트라 버그 가능 | 레슨 코드로 회귀 테스트, 문제 시 우회 또는 기여 |
| wasm32와 ESP32의 구조체 레이아웃 차이 | 플랫폼 바인딩이 필드 단위로 변환, 테스트로 고정 |
| MicroPython 추가로 펌웨어·RAM 증가 | 기능 최소 빌드, 실측 |
| 기능이 커져 펌웨어 크기 증가 | Launcher가 앱 크기에 맞춰 파티션을 만들므로 제한은 느슨함. `idf.py size`로 관리 |

## 8. 결정 사항

- 접속: 공유기(STA) + 자체 핫스팟(AP). USB 웹 접속은 하지 않음 (디버거 유지)
- 빌드: 브라우저 안에서 (C → WebAssembly, xcc)
- 실행: WAMR (C), MicroPython (Python), elf_loader (네이티브)
- 앱 API: ESP-IDF와 같은 이름과 시그니처
- Wi‑Fi 자격증명: NVS `cide` 네임스페이스
- 웹 IDE 파일: SD카드 `CardputerIDE/www`

## 9. 열린 질문

- 테스트할 태블릿 모델 (iPad / 안드로이드)
- 보유 외부 모듈 모델명 (L12 이후 레슨용)
- RGB LED 데이터 핀

## 참고 자료

- Cardputer-Adv 문서: https://docs.m5stack.com/en/core/Cardputer-Adv
- ESP32-S3 Technical Reference Manual, ESP-IDF 프로그래밍 가이드
- xcc (C → WebAssembly 컴파일러): https://github.com/tyfkda/xcc
- WAMR: https://components.espressif.com/components/espressif/wasm-micro-runtime
- MicroPython embed 포트: https://github.com/micropython/micropython/tree/master/ports/embed
- espressif/elf_loader: https://components.espressif.com/components/espressif/elf_loader
- M5Launcher: https://github.com/bmorcelli/Launcher
