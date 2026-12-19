# cardputer-elf-host

M5Stack Cardputer ADV에서 임베디드 기기 제어를 C로 배우기 위한 학습 플랫폼.

- **플랫폼 펌웨어**: 기존 M5Launcher를 유지한 채 Launcher로 설치한다. Mac에서 보낸 C 프로그램(ELF)을 Wi‑Fi로 받아 대신 실행한다.
- **레슨 프로그램**: ESP-IDF 드라이버 API와 데이터시트만으로 기기를 초기화부터 직접 제어한다.
- **흐름**: `nvim` 작성 → `cpx run lesson03` → 빌드·업로드·실행·로그 확인

배포는 M5Launcher로만 한다. **`idf.py flash`를 쓰지 않는다** — Launcher가 지워진다.

- 계획서: [docs/PLAN.md](docs/PLAN.md)
- 환경 준비: [docs/SETUP-macos.md](docs/SETUP-macos.md)
- 현재 단계: **P6 웹 IDE v1** ([결과](docs/notes/P6-results.md)) — `http://cardputer.local/`에서 C 앱 편집·브라우저 컴파일·실행·출력 확인. 설치: [web/README.md](web/README.md) · 다음 P7 Python 앱
