# cardputer-elf-host 계획서

> 대상: M5Stack **Cardputer ADV** (ESP32-S3FN8, 8MB Flash, PSRAM 없음)
> 작성: 2026-12-18 · 상태: 초안 v0.1

## 1. 목표

ESP-IDF(C)로 **호스트 펌웨어**를 직접 만들고, 그 위에서 **C로 작성한 앱(ELF)을 무선으로 올려 재플래시 없이 실행**하며 기기를 제어한다.

- ESP-IDF 실무 역량 학습: 드라이버, FreeRTOS, Wi‑Fi, HTTP, 파티션, 동적 로딩
- 기존 펌웨어 보존: 설치·업데이트는 **M5Launcher 경유**로만 하고, Launcher를 지우지 않는다
- 개발 환경: nvim + 터미널 (`idf.py`, `curl`)

### 비목표 (v1 범위 밖)

- 기기 위에서 C 컴파일(TCC 등) — 컴파일은 PC에서 한다
- 원본 Cardputer 지원 — ADV 전용으로 시작하고, 나중에 BSP만 교체해 확장 검토
- 앱 샌드박싱 — ELF는 네이티브라 앱이 죽으면 기기가 재부팅됨 (필요해지면 WAMR 검토)

## 2. 하드웨어 정리 (Cardputer ADV)

| 기능 | 부품 | 핀 / 주소 |
|---|---|---|
| LCD 240×135 | ST7789V2 (SPI) | MOSI G35, SCK G36, CS G37, DC(RS) G34, RST G33, BL G38 |
| 내부 I2C 버스 | — | SDA G8, SCL G9 |
| 키보드 | TCA8418 (I2C 0x34) | INT G11 |
| 오디오 코덱 | ES8311 (I2C 0x18) | I2S SCLK G41, LRCK G43, DSDIN G42, ASDOUT G46 |
| IMU | BMI270 (I2C 0x68) | 내부 I2C |
| IR 송신 | LED | G44 |
| microSD | SPI | CS G12, MOSI G14, CLK G40, MISO G39 |
| Grove | PORT.CUSTOM | G1, G2 |
| 배터리 전압 | ADC | G10 |
| RGB LED | — | 전원 G38(백라이트와 공유), 데이터 핀 **확인 필요** |

출처: M5Stack Cardputer-Adv 공식 문서. 실물 회로도와 교차 확인은 M2에서 한다.

## 3. 아키텍처

```
┌──────────── PC (nvim) ────────────┐        ┌──────────── Cardputer ADV ─────────────┐
│ app/blink.c                        │        │  Host firmware (ESP-IDF, C)             │
│   idf.py elf → blink.app.elf       │ Wi‑Fi  │  ┌ net: Wi‑Fi STA, mDNS, HTTP 서버      │
│   tools/push.sh blink              │──────▶ │  ├ loader: elf_loader + 앱 API 테이블   │
│   tools/log.sh  (로그 보기)         │◀────── │  ├ shell: esp_console (USB + 화면)      │
└────────────────────────────────────┘        │  ├ bsp: lcd / kbd / audio / ir / sd …   │
                                              │  └ storage: /sdcard/apps/*.elf          │
                                              └─────────────────────────────────────────┘
```

### 저장소 구조 (예정)

```
cardputer-elf-host/
├─ host/                  # 호스트 펌웨어 (ESP-IDF 프로젝트)
│  ├─ main/               # app_main, 부팅 순서
│  └─ components/
│     ├─ bsp_adv/         # 보드 드라이버 (lcd, kbd, audio, ir, sd, batt)
│     ├─ cp_net/          # Wi‑Fi, mDNS, HTTP 엔드포인트
│     ├─ cp_shell/        # esp_console 명령들
│     └─ cp_loader/       # elf_loader 래핑, 앱 API 심볼 등록
├─ sdk/                   # 앱 개발용 헤더 + CMake 템플릿
│  └─ include/cphost.h
├─ apps/                  # 예제 앱 (각각 ESP-IDF ELF 프로젝트)
│  ├─ hello/
│  ├─ kbd_echo/
│  ├─ ir_remote/
│  └─ grove_gpio/
├─ tools/                 # push.sh, run.sh, log.sh
└─ docs/                  # PLAN.md, 학습 노트
```

### 앱 API v0 (호스트가 ELF 앱에 열어주는 함수)

앱은 `cphost.h`만 include하고, 호스트가 `ESP_ELFSYM_EXPORT`로 등록한 함수만 호출할 수 있다.

```c
// 화면
void cp_lcd_clear(uint16_t color);
void cp_lcd_print(int x, int y, const char *text, uint16_t color);
// 입력
int  cp_kbd_get(uint32_t timeout_ms);       // 키 코드, 타임아웃이면 -1
// IR / 소리 / GPIO
int  cp_ir_send_nec(uint16_t addr, uint8_t cmd);
void cp_beep(uint32_t freq_hz, uint32_t ms);
int  cp_gpio_set(int grove_pin, int level);  // grove_pin: 1 또는 2
int  cp_gpio_get(int grove_pin);
// 공통
void cp_delay_ms(uint32_t ms);
void cp_log(const char *fmt, ...);           // 화면 + HTTP 로그로 출력
int  cp_api_version(void);                   // 호환성 확인용
```

### 무선 엔드포인트 (HTTP, `cardputer.local`)

| 메서드 | 경로 | 동작 |
|---|---|---|
| POST | `/apps/{name}` | ELF 업로드 → `/sdcard/apps/{name}.elf` |
| POST | `/run/{name}` | 앱 실행 |
| POST | `/stop` | 실행 중인 앱 중단 요청 |
| GET | `/apps` | 앱 목록 |
| GET | `/log` | 최근 로그 (v1은 폴링, 이후 WebSocket 검토) |

인증은 v1에서 공유 토큰 헤더 하나로 한다. 같은 공유기 안에서만 쓰는 것을 전제로 한다.

## 4. 배포 규칙 — Launcher 보존

- **`idf.py flash` 금지.** 부트로더와 파티션 테이블까지 덮어써서 Launcher가 지워진다.
- 호스트 업데이트는 `idf.py build` → `build/cardputer_elf_host.bin`(앱 전용 bin) → SD 복사 → Launcher에서 설치하는 순서로만 한다.
- 로그 보기는 `idf.py monitor`(읽기 전용)를 써도 된다.
- 자체 데이터 파티션(SPIFFS 등)은 쓰지 않는다. 앱·설정 파일은 SD카드, Wi‑Fi 정보는 NVS에 둔다. Launcher가 파티션 배치를 결정하므로, 여기에 의존하지 않는 편이 안전하다.
- 작업 전에 플래시 전체를 백업해 둔다: `esptool.py read_flash 0 0x800000 backup.bin`

## 5. 메모리 전략 (PSRAM 없음)

- ELF 앱은 내부 SRAM에 올라간다. Wi‑Fi와 HTTP 서버를 켠 상태에서 남는 힙을 M1에서 실측하고, 앱 크기 상한을 정한다. 예상치는 수십 KB이며, 확정은 측정 후에 한다.
- 힙에 올린 코드를 실행하려면 S3의 메모리 보호(`CONFIG_ESP_SYSTEM_MEMPROT_FEATURE`)를 꺼야 할 가능성이 높다. M1에서 확인한다.
- 큰 ELF 파일은 `esp_elf_relocate_source()`로 SD에서 스트리밍해 로드한다. 파일 버퍼를 통째로 RAM에 올리지 않기 위해서다.
- LCD 프레임버퍼는 전체 버퍼(약 64KB) 대신 부분 버퍼를 쓴다.

## 6. 마일스톤

| # | 내용 | 완료 기준 | 배우는 것 |
|---|---|---|---|
| M0 | 환경 구축 | ESP-IDF v5.5 설치, nvim + clangd(`compile_commands.json`), hello_world를 Launcher로 설치해 로그 확인 | 툴체인, `idf.py`, 앱 bin 구조 |
| **M1** | **ELF 동작 검증 (진행 여부 판단)** | `elf_console_example`을 ADV용으로 빌드해 Launcher로 설치, SD의 hello ELF 실행 성공, 남는 힙 측정 | elf_loader, menuconfig, 메모리 맵 |
| M2 | BSP: LCD · 키보드 · 배터리 | `esp_lcd`로 글자 출력, TCA8418 키 입력이 화면에 표시됨 | SPI, `i2c_master`, 인터럽트, ADC |
| M3 | 셸 | USB 시리얼과 화면 콘솔에서 `ls`, `run`, `free`, `wifi set` 동작 | `esp_console`, FreeRTOS 태스크 |
| M4 | 무선 | Wi‑Fi 접속, `cardputer.local`로 업로드 → 실행 → 로그 확인 | Wi‑Fi STA, NVS, mDNS, `esp_http_server` |
| M5 | 앱 SDK + 예제 | `cphost.h` 배포, hello / kbd_echo / grove_gpio 앱이 무선으로 실행됨 | 심볼 export, ABI 설계, CMake |
| M6 | IR · 오디오 | ir_remote 앱으로 TV 제어, `cp_beep` 소리 출력 | RMT(38kHz 캐리어), I2S, ES8311 |
| M7 | (선택) 개선 | 앱 중단·워치독 처리, WebSocket 로그, 호스트 무선 업데이트 검토 | 태스크 관리, OTA |

**M1이 실패하면**: ELF 대신 WAMR(WebAssembly) 런타임으로 바꾼다. 아키텍처와 API 설계는 그대로 유지하고 `cp_loader`만 교체한다.

## 7. 리스크

| 리스크 | 영향 | 대응 |
|---|---|---|
| PSRAM이 없어 ELF 로딩 공간 부족 | 앱 크기 제한 | M1에서 실측, 스트리밍 로드, Wi‑Fi 버퍼 축소 |
| S3 메모리 보호가 실행을 막음 | 로딩 실패 | MEMPROT 해제, 안 되면 WAMR |
| Launcher 파티션 크기 제약 | 호스트가 안 들어감 | `idf.py size`로 상시 관리, 로그 레벨·기능 축소 |
| 앱 크래시로 기기 재부팅 | 개발 흐름 끊김 | 부팅 시 자동 실행 금지, 크래시 로그를 NVS에 저장 |
| 앱 실행 중 무한 루프 | 응답 없음 | 앱을 별도 태스크에서 실행, `/stop`과 키 조합으로 중단 |
| 핀·주소 오기 | 드라이버 오동작 | M2에서 I2C 스캔과 회로도로 교차 확인 |

## 8. 결정 사항

- 언어: C (C++ 사용 안 함 — elf_loader의 C++ 제약 회피)
- ESP-IDF 버전: v5.5.x로 고정 (M0에서 확정)
- 대상 기기: ADV 전용
- 앱 저장소: SD카드 `/sdcard/apps`

## 9. 열린 질문

- RGB LED 데이터 핀
- Launcher가 ADV에 잡는 앱 파티션의 실제 크기 (M0에서 `CFG → List of Partitions`로 확인)
- Launcher로 돌아가는 방법과, 호스트를 무선으로 업데이트할 수 있는지 여부

## 참고 자료

- M5Stack Cardputer-Adv 문서: https://docs.m5stack.com/en/core/Cardputer-Adv
- espressif/elf_loader: https://components.espressif.com/components/espressif/elf_loader
- elf_console_example: https://components.espressif.com/components/espressif/elf_loader/versions/1.3.1/examples/elf_console_example
- espp/m5stack-cardputer: https://components.espressif.com/components/espp/m5stack-cardputer
- M5Launcher: https://github.com/bmorcelli/Launcher
- WAMR (대안): https://components.espressif.com/components/espressif/wasm-micro-runtime
