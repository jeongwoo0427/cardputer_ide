# P2 실기 테스트 — Wi‑Fi로 `cide run`

P2 목표: 맥에서 `cide run hello` 한 줄로 **빌드 → Wi‑Fi 업로드 → 실행 → 출력 확인**이 되는지 확인한다.

## 1. Wi‑Fi 설정 파일 (SD카드)

SD카드에 `CardputerIDE/wifi.txt`를 만든다. 맥 다운로드/CardputerIDE의 `wifi.txt.example`을 복사해서 이름을 바꾸고 값을 채우면 된다.

```
ssid=공유기이름
password=비밀번호
host=cardputer
```

- 2.4GHz Wi‑Fi만 된다 (ESP32-S3는 5GHz 미지원).
- 맥과 같은 공유기에 연결되어야 한다.
- 이 파일은 SD카드에만 있고 저장소에는 올라가지 않는다. 플랫폼은 Launcher와 같이 쓰는 NVS 영역에 아무것도 쓰지 않는다.

## 2. 플랫폼 설치

`CardputerIDE/cardputer_ide.bin`(v0.3.0-p2)을 Launcher로 설치한다.

화면:

```
CardputerIDE  0.3.0-p2
wifi: 192.168.x.x          ← 초록색이면 연결됨
cardputer.local
ready - cide run <app>
```

## 3. 맥에서 실행

ESP-IDF가 설치되어 있어야 한다 (`docs/SETUP-macos.md`).

```sh
cd cardputer_ide
git pull
get_idf
tools/cide info            # 연결 확인
tools/cide run hello a b   # 빌드 → 업로드 → 실행
```

기대 출력:

```
[cide] building apps/hello ...
[cide] built apps/hello/build/hello.app.elf (1668 bytes)
[cide] uploaded hello.elf (1668 bytes) to cardputer.local

=== run #1: /sdcard/CardputerIDE/apps/hello.elf ===
hello from an ELF app! argc=3
  argv[0] = hello
  argv[1] = a
  argv[2] = b
...
=== run #1: exit 42, 1500 ms, heap used ... B, leak 0 B ===
[cide] hello exited with 42
```

백라이트가 3번 깜빡이고, 화면에 `last hello: rc=42`가 나온다.

- 앱을 처음 빌드할 때는 ESP-IDF 전체를 한 번 컴파일하므로 1분 정도 걸린다. 그다음부터는 몇 초면 된다.
- 편하게 쓰려면 `~/.zshrc`에 `export PATH="$HOME/<저장소 경로>/tools:$PATH"`를 추가해서 `cide`만 입력해도 되게 한다.

## 4. 새 앱 만들어 보기

```sh
cide new blink
nvim apps/blink/main/main.c
cide run blink
```

## 잘 안 될 때

| 증상 | 확인 |
|---|---|
| 화면에 `wifi: no CardputerIDE/wifi.txt` | SD카드 경로와 파일 이름 확인 (`CardputerIDE/wifi.txt`) |
| `wifi: joining ...`에서 멈춤 | 2.4GHz인지, 비밀번호가 맞는지 확인 |
| `cannot reach cardputer.local` | 화면의 IP로 시도: `CIDE_HOST=192.168.x.x cide info` |
| 앱이 끝나지 않음 | `cide reboot` (P3에서 정식 중단 기능 추가 예정) |
| `load failed` | 플랫폼이 export하지 않은 함수를 사용함. 로그에 함수 이름이 나온다 |

## 공유할 것

1. 화면 사진 (Wi‑Fi 연결 후)
2. `cide run hello a b` 출력 전체
3. 안 됐다면 어느 단계에서 어떤 메시지가 나왔는지
