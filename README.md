# cardputer-elf-host

M5Stack Cardputer ADV용 ESP-IDF 펌웨어. 기존 M5Launcher를 유지한 채 Launcher로 설치하고, 그 안에서 C로 작성한 기기 제어 프로그램을 돌린다.

- 드라이버는 데이터시트를 보고 C로 직접 작성한다 (고수준 라이브러리 미사용)
- 프로그램은 펌웨어 내장 모듈 + Wi‑Fi로 올리는 ELF 앱 두 가지로 실행한다
- 배포는 M5Launcher를 통해서만 한다. **`idf.py flash`를 쓰지 않는다** — Launcher가 지워진다

계획서: [docs/PLAN.md](docs/PLAN.md)

상태: 계획 단계 (M0 전)
