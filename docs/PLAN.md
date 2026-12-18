# cardputer-elf-host 계획서

> 대상: M5Stack **Cardputer ADV** (ESP32-S3FN8, 8MB Flash, PSRAM 없음)
> 개발 PC: macOS · 편집기: nvim · 언어: C
> 작성: 2026-12-18 · 상태: v0.2

## 1. 목표와 원칙

### 목표

Cardputer의 **기존 M5Launcher를 유지**하면서, Launcher에 우리가 만든 ESP-IDF 펌웨어를 설치한다. 그 펌웨어 안에서 기기 제어 프로그램을 이것저것 돌려본다.

핵심은 **실제 임베디드 개발 수준의 기기 제어**다. Python, Arduino, M5 라이브러리처럼 내부를 감춘 상태에서 "돌아간다"로 끝내지 않는다. C로 데이터시트와 레퍼런스 매뉴얼을 읽고, 버스 트랜잭션·레지스터·타이밍·인터럽트·DMA 수준까지 내려가서 직접 제어한다.

### 원칙

1. **드라이버는 데이터시트를 보고 직접 작성한다.** 코어 코드에는 M5Unified, M5GFX, espp, LVGL, Arduino를 쓰지 않는다. 이 라이브러리들은 "내 드라이버가 맞게 동작하는지" 비교하는 참고용으로만 본다.
2. **ESP-IDF 드라이버 API는 쓴다.** `i2c_master`, `spi_master`, `rmt`, `i2s`, `ledc`, `gptimer`, `uart`는 현업 ESP32 펌웨어의 표준이다. 그 아래 LL/레지스터 계층은 별도 "심화 트랙"에서 직접 만져본다.
3. **눈으로 확인한다.** 모든 버스 트래픽은 로직 애널라이저로 실제 파형을 보고 데이터시트의 타이밍 다이어그램과 대조한다.
4. **Launcher는 절대 지우지 않는다.** (5장 배포 규칙)

### 하지 않는 것 (v1)

- 기기 위에서 C 컴파일 — 컴파일은 macOS에서 한다
- 원본 Cardputer 지원 — ADV 전용
- 앱 샌드박싱 — ELF 앱이 죽으면 기기가 재부팅된다 (감수)

## 2. 하드웨어

### 2.1 내장 부품 (Cardputer ADV)

| 기능 | 부품 | 연결 |
|---|---|---|
| LCD 240×135 | ST7789V2 | SPI: MOSI G35, SCK G36, CS G37, DC G34, RST G33, BL G38 |
| 내부 I2C 버스 | — | SDA G8, SCL G9 |
| 키보드 | TCA8418 | I2C 0x34, INT G11 |
| 오디오 코덱 | ES8311 | I2C 0x18, I2S SCLK G41 / LRCK G43 / DSDIN G42 / ASDOUT G46 |
| IMU | BMI270 | I2C 0x68 |
| IR 송신 | IR LED | G44 |
| microSD | — | SPI: CLK G40, MOSI G14, MISO G39, CS G12 |
| 배터리 전압 | 분압 + ADC | G10 |
| RGB LED | — | 전원 G38(백라이트와 공유), 데이터 핀 **확인 필요** |

### 2.2 외부 확장 포트

| 포트 | 핀 | 용도 |
|---|---|---|
| Grove (HY2.0-4P) | G1, G2, 5V, GND | 아날로그 센서, PWM(서보), 1-wire, 소프트 I2C |
| EXT 14P | SPI SCK G40 / MOSI G14 / MISO G39 / CS G5 | 외부 SPI 장치 (**SD카드와 같은 버스**) |
| | I2C G8 / G9 | 외부 I2C 장치 (**내장 I2C 버스와 공유**) |
| | UART TX G13 / RX G15 | GPS, RS485 트랜시버 등 |
| | G3, G4, G6 | 범용 GPIO (RESET / INT / BUSY 라벨) |
| | 5VIN, 5VOUT, GND | 전원 |

주의:
- **신호 레벨은 3.3V다.** Grove 전원은 5V라서, 5V 풀업이 달린 센서 모듈을 그냥 연결하면 핀이 손상될 수 있다. 연결 전에 모듈 회로를 확인한다.
- **외부 I2C는 내장 버스와 공유된다.** 주소 충돌(0x34, 0x18, 0x68)을 피하고, 버스 잠금과 오류 복구를 설계에 넣는다. 공유 버스 설계 자체가 학습 포인트다.
- **SD와 외부 SPI는 같은 버스다.** CS로 구분하고, 버스 공유 시 클럭·모드 전환을 다룬다.
- **서보, 릴레이, 모터는 별도 전원을 쓰고 GND만 공통으로 묶는다.**

### 2.3 필요한 장비

| 장비 | 용도 | 우선순위 |
|---|---|---|
| 로직 애널라이저 (24MHz 8ch 저가형 + PulseView/sigrok) | I2C·SPI·UART·IR 파형 확인 | **필수** |
| 점퍼선, 브레드보드, Grove↔듀폰 케이블 | 외부 모듈 연결 | 필수 |
| 멀티미터 | 전압, 전원 확인 | 필수 |
| 레벨 시프터, 외부 5V 전원 | 5V 모듈, 액추에이터 | 모듈에 따라 |
| 저가 오실로스코프 | PWM, 아날로그 신호 | 선택 |

## 3. 아키텍처

### 3.1 전체 구조

```
┌──────── macOS (nvim) ────────┐          ┌──────────── Cardputer ADV ──────────────┐
│ firmware/  idf.py build      │ SD카드    │ M5Launcher (그대로 유지)                  │
│   → app .bin ───────────────────────────▶│  └ 우리 펌웨어 설치                       │
│                              │          │                                          │
│ apps/x/    idf.py elf        │ Wi‑Fi    │ 우리 펌웨어                               │
│   → x.app.elf ──────────────────────────▶│  ├ 내장 모듈: 드라이버·서비스 (C)          │
│ tools/push.sh, log.sh  ◀─────────────────│  ├ 셸: esp_console (USB + 화면)          │
└──────────────────────────────┘          │  ├ 네트워크: Wi‑Fi, mDNS, HTTP            │
                                          │  └ 로더: elf_loader → ELF 앱 실행          │
                                          └──────────────────────────────────────────┘
```

### 3.2 프로그램을 넣는 두 가지 방식

| | 내장 모듈 | ELF 앱 |
|---|---|---|
| 위치 | 펌웨어에 컴파일됨 | SD카드 `/sdcard/apps` |
| 업데이트 | 빌드 → SD → Launcher 재설치 | Wi‑Fi 업로드 → 즉시 실행 |
| 적합한 일 | ISR, DMA, 타이밍이 중요한 드라이버, 상시 동작 서비스 | 실험, 프로토콜 테스트, 데모, 드라이버 사용 코드 |
| 예 | TCA8418 드라이버, ST7789 드라이버, RMT 인코더 | 센서 값 읽어서 출력, IR 리모컨, 서보 스윕 |

ISR은 IRAM에 있어야 하고, ELF 앱은 언제든 언로드된다. 그래서 인터럽트 핸들러와 DMA 콜백은 항상 내장 모듈에 둔다.

### 3.3 계층 구조

```
앱 (ELF / 셸 명령)
  └ 서비스      : console, net, loader, 텍스트 렌더러
    └ 디바이스 드라이버 : tca8418, st7789, es8311, bmi270, 외부 센서…   ← 데이터시트 기반, 직접 작성
      └ ESP-IDF 드라이버 : i2c_master, spi_master, rmt, i2s, ledc, uart
        └ HAL / LL / 레지스터                                        ← 심화 트랙에서 직접 다룸
          └ ESP32-S3 하드웨어
```

### 3.4 앱이 쓰는 API — 실제 ESP-IDF API 그대로

앱에 장난감용 래퍼(`cp_lcd_print` 같은 것)를 주지 않는다. 호스트는 **ESP-IDF 드라이버 API와 보드 핸들**을 export하고, 앱은 현업 코드와 같은 방식으로 작성한다. Espressif BSP의 관례를 따른다.

```c
// apps/kbd_raw/main/main.c — TCA8418 레지스터를 직접 읽는 ELF 앱
#include "board.h"                 // 호스트가 제공: 버스·핀 핸들
#include "driver/i2c_master.h"

#define TCA8418_REG_KEY_LCK_EC  0x03   // 데이터시트: 이벤트 카운트
#define TCA8418_REG_KEY_EVENT_A 0x04   // 데이터시트: 이벤트 FIFO

int main(int argc, char *argv[])
{
    i2c_master_dev_handle_t kbd = board_i2c_dev(BOARD_DEV_TCA8418);
    uint8_t reg = TCA8418_REG_KEY_LCK_EC, cnt;
    ESP_ERROR_CHECK(i2c_master_transmit_receive(kbd, &reg, 1, &cnt, 1, 100));
    printf("pending events: %d\n", cnt & 0x0F);
    return 0;
}
```

export 정책:
- `driver/*`, FreeRTOS 공개 API(태스크, 큐, 세마포어), `esp_log`, `esp_timer`, libc 일부
- 보드 핸들: `board_i2c_bus()`, `board_i2c_dev()`, `board_spi_host()`, `board_lcd()`, 핀 정의
- 등록 방식: `ESP_ELFSYM_EXPORT()` 테이블. 내부 전용 함수는 export하지 않는다.
- 앱이 레지스터를 직접 건드리는 것(`REG_WRITE` 등)은 허용한다. 주소 매크로라서 export가 필요 없다.

### 3.5 저장소 구조

```
cardputer-elf-host/
├─ firmware/                    # 호스트 펌웨어 (ESP-IDF 프로젝트)
│  ├─ main/                     # app_main, 부팅 순서
│  └─ components/
│     ├─ board/                 # 핀맵, 버스 초기화, 핸들 제공
│     ├─ drv_tca8418/           # 키보드 드라이버
│     ├─ drv_st7789/            # LCD 드라이버
│     ├─ drv_es8311/            # 오디오 코덱 드라이버
│     ├─ drv_bmi270/            # IMU 드라이버
│     ├─ drv_ir_nec/            # RMT 기반 NEC 인코더
│     ├─ svc_console/           # esp_console 명령, 화면 콘솔
│     ├─ svc_net/               # Wi‑Fi, mDNS, HTTP 업로드
│     └─ svc_loader/            # elf_loader, 심볼 export 테이블
├─ sdk/                         # ELF 앱용 헤더(board.h) + CMake 템플릿
├─ apps/                        # ELF 앱 (각각 ESP-IDF 프로젝트)
├─ lab/                         # 심화 트랙: 레지스터 직접 제어 실험
├─ tools/                       # push.sh, log.sh, backup.sh
└─ docs/
   ├─ PLAN.md
   ├─ datasheets.md             # 데이터시트 링크 + 읽은 섹션 메모
   └─ notes/                    # 마일스톤별 학습 노트, 파형 캡처
```

## 4. 마일스톤

각 마일스톤은 **현업 포인트**(실제로 부딪히는 문제), **결과물**, **검증 방법**으로 정의한다. 검증에는 가능한 한 로직 애널라이저 캡처를 `docs/notes/`에 남긴다.

### Phase 0 — 기반

| # | 내용 | 현업 포인트 | 완료 기준 |
|---|---|---|---|
| M0 | 환경 구축 | ESP-IDF 툴체인, `sdkconfig`, 앱 이미지 구조, 부팅 로그 읽기 | macOS에 ESP-IDF v5.5 설치, nvim + clangd 연동, 플래시 백업, hello를 Launcher로 설치해 `idf.py monitor`로 로그 확인 |
| **M1** | **ELF 로딩 검증 (진행 여부 판단)** | 링커, 재배치, 메모리 맵(IRAM/DRAM), 메모리 보호 | `elf_console_example`이 ADV에서 SD의 ELF 실행, Wi‑Fi 켠 상태의 남는 힙 측정 |

M1이 실패하면 로더만 WAMR(WebAssembly)로 바꾼다. 나머지 계획은 그대로 간다.

### Phase 1 — 내장 부품을 데이터시트로 제어

| # | 내용 | 현업 포인트 | 완료 기준 |
|---|---|---|---|
| M2 | GPIO와 백라이트 | IO MUX / GPIO 매트릭스, 드라이브 세기, `gpio` 드라이버 vs `GPIO_OUT_W1TS_REG` 직접 쓰기 | 두 방식으로 G38 토글, 최대 토글 속도를 로직 애널라이저로 비교 |
| M3 | I2C + TCA8418 키보드 | I2C 프로토콜(START/ACK/NACK, 반복 START), 레지스터 맵, 키 매트릭스 설정, INT → ISR → 큐 → 태스크 | 버스 스캔으로 0x18/0x34/0x68 확인, 키 입력이 이벤트로 들어옴, 파형으로 트랜잭션 해석 |
| M4 | SPI + ST7789 LCD | 초기화 명령 시퀀스(SLPOUT, COLMOD, MADCTL, CASET/RASET, RAMWR), 135×240 창 오프셋, DC 핀 타이밍, DMA 전송 | 화면 채우기, 비트맵 폰트로 글자 출력, DMA 유무 속도 비교 |
| M5 | 콘솔 통합 | 태스크 우선순위, 공유 자원 보호(뮤텍스), 이벤트 기반 설계 | USB와 화면 양쪽에서 셸 동작: `i2c scan`, `reg read`, `free`, `tasks` |

### Phase 2 — 무선과 앱 실행

| # | 내용 | 현업 포인트 | 완료 기준 |
|---|---|---|---|
| M6 | Wi‑Fi + HTTP + ELF 앱 | Wi‑Fi 이벤트 루프, NVS, mDNS, HTTP 서버, 심볼 export와 ABI | `push.sh kbd_raw`로 업로드 → 실행 → 로그 확인, 위 3.4 예제 앱 동작 |

### Phase 3 — 심화 내장 주변장치

| # | 내용 | 현업 포인트 | 완료 기준 |
|---|---|---|---|
| M7 | IR 송신 (RMT) | NEC 프로토콜 프레임(리더, 비트 인코딩, 반복 코드), 38kHz 캐리어, RMT 인코더 작성 | 실제 TV 제어, 파형이 프로토콜 규격과 일치 |
| M8 | 오디오 (I2S + ES8311) | 클럭 트리(MCLK/BCLK/LRCK 비율), 코덱 레지스터 초기화, I2S DMA 버퍼, 언더런 | 사인파 재생, SD의 WAV 재생, 마이크 녹음 후 재생 |
| M9 | IMU (BMI270) | 초기화 시 설정 블롭(약 8KB) 업로드라는 실제 칩의 까다로운 절차, FIFO, 데이터 레디 인터럽트 | 가속도·자이로 값 실시간 표시, 기울기로 화면 회전 |
| M10 | 배터리 ADC | ADC 비선형성과 캘리브레이션, 분압 계산, 노이즈 필터링 | 멀티미터 측정값과 오차 비교 |

### Phase 4 — 외부 모듈

보유 모듈에 맞춰 세부 항목을 확정한다 (9장 열린 질문).

| # | 내용 | 현업 포인트 | 완료 기준 |
|---|---|---|---|
| M11 | Grove I2C 센서 | 공유 버스에 외부 장치 추가, CRC 검증, 측정 대기 시간, 버스 오류 복구 | 데이터시트만 보고 드라이버 작성, 값이 참고 라이브러리 결과와 일치 |
| M12 | 액추에이터 | 서보 PWM(LEDC 주기·듀티 계산), WS2812(RMT 타이밍), 릴레이(역기전력, 별도 전원) | 서보 각도 제어, LED 스트립 애니메이션, 릴레이 안전 동작 |
| M13 | UART 장치 | UART 이벤트 큐, 링 버퍼, 프레이밍, GPS NMEA 파싱 또는 RS485 Modbus RTU(CRC16, 3.5문자 간격) | 연속 수신 중 데이터 유실 없음, Modbus 장치 읽기/쓰기 |
| M14 | 외부 SPI 장치 | SD와 버스 공유, 장치별 클럭·모드, CS 관리 | SD 접근과 외부 장치 통신이 동시에 정상 동작 |

### Phase 5 — 심화 트랙 (`lab/`)

| # | 내용 | 현업 포인트 |
|---|---|---|
| L1 | 레지스터로 UART 송신 | ESP32-S3 TRM 보고 드라이버 없이 FIFO에 직접 쓰기 |
| L2 | 하드웨어 타이머 + ISR | 인터럽트 지연시간 측정, IRAM 배치, ISR 안전 API |
| L3 | 저전력 | light/deep sleep, 키보드 INT로 깨우기, 소비 전류 측정 |
| L4 | 장애 대응 | 워치독, 패닉 로그를 SD에 저장, 브라운아웃 |

## 5. 배포 규칙 — Launcher 보존

- **`idf.py flash` 금지.** 부트로더와 파티션 테이블을 덮어써서 Launcher가 지워진다.
- 펌웨어 설치는 `idf.py build` → 앱 전용 `.bin` → SD카드 → Launcher 설치 순서로만 한다.
- `idf.py monitor`는 읽기 전용이라 써도 된다.
- 자체 데이터 파티션(SPIFFS 등)은 만들지 않는다. 파일은 SD카드, 설정은 NVS에 둔다. 파티션 배치는 Launcher가 결정한다.
- 작업 전 플래시 전체 백업: `esptool.py read_flash 0 0x800000 backup.bin` (`tools/backup.sh`)

## 6. 메모리 전략 (PSRAM 없음)

- ELF 앱은 내부 SRAM에 올라간다. M1에서 Wi‑Fi·HTTP 서버를 켠 상태의 남는 힙을 재고, 앱 크기 상한을 정한다.
- 힙 코드 실행을 위해 메모리 보호 설정 변경이 필요할 수 있다 (M1에서 확인).
- 큰 ELF는 SD에서 스트리밍 로드(`esp_elf_relocate_source()`)한다.
- LCD는 전체 프레임버퍼(약 64KB) 대신 줄 단위 DMA 버퍼를 쓴다.

## 7. 리스크

| 리스크 | 대응 |
|---|---|
| PSRAM이 없어 ELF 공간 부족 | 실측 후 상한 설정, 스트리밍 로드, Wi‑Fi 버퍼 축소, 안 되면 WAMR |
| Launcher 앱 파티션 크기 제약 | `idf.py size`로 상시 관리 |
| 앱 크래시 → 재부팅 | 부팅 시 앱 자동 실행 금지, 크래시 정보를 NVS에 저장 |
| 공유 I2C 버스에서 외부 장치가 버스를 잠금 | 버스 복구 루틴(SCL 클럭 펄스), 타임아웃 |
| 5V 모듈로 인한 핀 손상 | 연결 전 회로 확인, 레벨 시프터 |
| 핀·주소 오기 | M3에서 버스 스캔과 회로도로 교차 확인 |

## 8. 결정 사항

- C만 사용 (C++ 미사용)
- ESP-IDF v5.5.x 고정 (M0에서 정확한 버전 확정)
- ADV 전용
- 코어 드라이버는 데이터시트 기반 직접 구현, 고수준 라이브러리 미사용
- 프로그램 방식: 내장 모듈 + ELF 무선 앱 병행

## 9. 열린 질문

- 보유한 외부 모듈의 정확한 모델명 (Phase 4 세부 확정용)
- RGB LED 데이터 핀
- Launcher가 ADV에 잡는 앱 파티션 크기 (M0에서 Launcher `CFG → List of Partitions`로 확인)

## 참고 자료

- Cardputer-Adv 문서: https://docs.m5stack.com/en/core/Cardputer-Adv
- ESP32-S3 Technical Reference Manual (Espressif 공식 사이트)
- ESP-IDF 프로그래밍 가이드 (ESP32-S3)
- 데이터시트: TCA8418 (TI), ST7789V2 (Sitronix), ES8311 (Everest Semi), BMI270 (Bosch)
- espressif/elf_loader: https://components.espressif.com/components/espressif/elf_loader
- M5Launcher: https://github.com/bmorcelli/Launcher
- WAMR (대안 로더): https://components.espressif.com/components/espressif/wasm-micro-runtime
