# CardputerIDE

M5Stack Cardputer ADV에서 임베디드 기기 제어를 C(와 Python)로 배우기 위한 학습 플랫폼.

- **펌웨어**: 0.9부터 플래시 8MB 전체를 직접 쓴다 (M5Launcher 없음). 앱 슬롯 2개(OTA)라 업데이트는 와이파이/USB 네트워크로 하고, 새 펌웨어가 20초 안에 죽으면 이전 슬롯으로 자동 복귀한다.
- **웹 IDE**: `http://cardputer.local/` (USB 케이블: `http://192.168.7.1/`). SD카드 전체 탐색기, C(브라우저 컴파일)·Python 앱, vim 키, 단축키 설정 — [web/README.md](web/README.md)
- **흐름**: IDE(또는 `nvim` + `tools/cide`)에서 작성 → 빌드(`CardputerIDE/apps`) → 실행·로그

## 설치·업데이트

| 상황 | 방법 |
|---|---|
| 처음 한 번 (또는 복구) | 전원 OFF → **G0 누른 채 USB 연결**(다운로드 모드) → [설치 페이지](https://jeongwoo0427.github.io/cardputer_ide/) 또는 `tools/install/flash-usb.command` → 끝나면 케이블 빼고 전원 껐다 켜기. 저장된 와이파이(NVS)와 SD는 그대로 (Erase 안 하면) |
| 그 다음부터 | IDE 명령 "Device: Check for Updates" 또는 `tools/install/update.sh` (POST `/ota`) |

USB 포트는 기본이 **네트워크 모드**(CDC-ECM: macOS·Linux·iPadOS·Android)라 esptool이 안 붙는다. USB로 구워야 하면 카드퓨터 Settings → "Reboot for flashing (USB serial)" (flash-usb.command는 접속되면 이걸 자동으로 요청한다).

- 계획서: [docs/PLAN.md](docs/PLAN.md) · 환경 준비: [docs/SETUP-macos.md](docs/SETUP-macos.md)
- 현재: **0.9.5** — 백라이트 PWM 256Hz(5kHz에선 화면이 꺼져 보임), 화면 밝기·자동 어둡게/끄기/잠자기, IDE 설정창(모든 설정·기기 제어), 다크/라이트 테마, 인터넷 업데이트, 아이콘 앱 그리드, USB 네트워크, OTA
