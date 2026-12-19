# P1 실기 테스트 — ELF 앱 실행 검증

P1 목표: SD카드에 있는 C 프로그램(ELF)을 플랫폼이 불러와 실행할 수 있는지 확인한다. 이게 되면 이후 레슨 프로그램은 플랫폼 재설치 없이 돌릴 수 있다.

## 준비물 (맥 다운로드/CardputerIDE 폴더)

```
CardputerIDE/
├─ cardputer_ide.bin     # v0.2.0-p1 플랫폼
└─ apps/
   └─ hello.elf         # 테스트 앱 (1.6KB)
```

직접 빌드할 때:

```sh
cd firmware && idf.py build          # → build/cardputer_ide.bin
cd ../apps/hello && idf.py build     # → build/hello.app.elf  (SD에는 hello.elf로 복사)
```

## 설치

1. `cide` 폴더를 통째로 SD카드 맨 위에 덮어쓴다. `CardputerIDE/apps/hello.elf`가 있어야 한다.
2. Launcher에서 `CardputerIDE/cardputer_ide.bin`을 다시 설치한다.

## 확인

부팅하면 LCD 테스트(1.5초) → 상태 화면이 나오고, 이어서 hello 앱이 자동으로 실행된다.

- **화면 백라이트가 3번 깜빡인다** ← ELF 앱이 하드웨어를 직접 제어했다는 증거
- 상태 화면 아래쪽 두 줄:

```
elf OK rc=42 1668B load ..ms     ← 앱이 main()에서 42를 반환
elf used ..K, leak 0B            ← 앱이 쓴 메모리, 언로드 후 누수
```

실패하면 빨간 글씨로 `elf FAIL err=...`가 나온다.

## 공유할 것

1. 백라이트가 3번 깜빡였는지
2. 상태 화면 사진 (특히 `elf` 두 줄)
3. 가능하면 시리얼 로그: `hello from an ELF app!`부터 `exited with 42`까지
