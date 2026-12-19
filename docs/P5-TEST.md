# P5 실기 테스트 — 네트워크

P5 목표: SD카드 파일 없이 기기 키보드만으로 Wi‑Fi를 설정하고, 공유기가 없을 때는 카드퓨터가 직접 핫스팟을 띄운다.

- 공유기 검색 → 선택 → 키보드로 비밀번호 입력 → 연결
- 성공한 네트워크는 기기 안(NVS `cide` 네임스페이스)에 저장, 최대 5개, 최근 사용 순
- 부팅하면 저장된 네트워크 중 신호가 가장 센 곳에 자동 연결
- 연결할 곳이 없으면 핫스팟 `CardputerIDE-xxxx` 자동 시작 (Settings에서 끌 수 있음)
- 핫스팟 접속용 QR, 페이지 주소 QR
- 핫스팟에 붙으면 설정 페이지가 자동으로 뜸 (캡티브 포털). 브라우저에서도 Wi‑Fi 설정 가능

## 설치

Launcher가 만든 `cide` 파티션에 그대로 덮어쓴다 (Launcher와 다른 영역은 건드리지 않음). Chrome의 웹 플래셔 탭은 닫아 둔다 — 열려 있으면 포트를 잡고 있다.

```sh
cd ~/development/cpx-flasher
P=/dev/cu.usbmodem1101
esptool -p $P read-flash 0x8000 0xC00 /tmp/pt.bin
# (옛 M5Launcher 방식, 0.9부터는 쓰지 않음) 앱 파티션 주소를 찾아서
esptool -p $P -b 921600 write-flash <앱 파티션 주소> cardputer_ide_p5.bin
```

## 1. 기존 wifi.txt 가져오기

SD카드에 `CardputerIDE/wifi.txt`가 있으면 첫 부팅 때 NVS로 옮기고 파일 이름을 `wifi.txt.imported`로 바꾼다. 비밀번호가 평문으로 남는 게 싫으면 그 파일은 지워도 된다. 없으면 이 단계는 건너뛴다.

## 2. 키보드로 연결

1. 메뉴 **Wi‑Fi → Scan & join**
2. 목록에서 공유기 선택 (`*` 저장됨, `o` 비밀번호 없음, `####` 신호)
3. 비밀번호 입력 → Enter

| 키 | 동작 |
|---|---|
| 일반 키, Shift | 문자 입력 (`;` `.` `` ` ``도 문자로 들어감) |
| Backspace | 한 글자 지우기 |
| Tab | 비밀번호 보이기/숨기기 |
| Enter | 연결 |
| Esc (fn+`) 또는 G0 | 취소 |

기대 결과: `connected`, IP, `http://cardputer.local`, `saved on this device`.

- 비밀번호를 일부러 틀리게 넣어 보기 → `failed: wrong password` 후 다시 입력할지 물어봄
- 목록에 없는 숨김 네트워크는 맨 아래 `[ hidden network ]`

## 3. 재부팅 후 자동 연결

Settings → Reboot. 홈 화면 아래 줄이 `wifi 192.168.x.x`가 되면 성공 (보통 5초 안).

## 4. 저장된 네트워크

Wi‑Fi → Saved networks → 선택 → Connect now / Forget. Forget하면 비밀번호도 지워진다.

## 5. 핫스팟과 QR

1. WebUI → `Hotspot: OFF (turn on)` → QR 화면이 바로 뜬다
2. 폰 카메라로 왼쪽 QR(1 join wifi) → `CardputerIDE-xxxx`에 접속
3. 설정 페이지가 자동으로 떠야 한다. 안 뜨면 오른쪽 QR(2 open page) 또는 `http://192.168.4.1`
4. 페이지에서 Scan → 공유기 선택 → 비밀번호 → Connect. 연결되는 순간 핫스팟 채널이 바뀌어 폰이 잠깐 끊겼다 다시 붙을 수 있다.

핫스팟 비밀번호는 처음 한 번 무작위로 만들어 저장하므로 QR은 계속 같다.

## 6. 자동 핫스팟

저장된 네트워크를 전부 Forget하거나 공유기가 없는 곳에서 켜면, 몇 초 뒤 홈 화면 아래 줄이 `hotspot CardputerIDE-xxxx`로 바뀐다. 공유기에 다시 연결되면 (핫스팟에 붙은 기기가 없을 때) 자동으로 꺼진다. Settings → `Auto hotspot`으로 끌 수 있다.

## 문제가 생기면

| 증상 | 확인 |
|---|---|
| Wi‑Fi → Status에 `storage: NOT SAVED` | NVS를 열 수 없음. 이번 부팅 동안만 동작한다. 시리얼 로그의 `NVS unavailable (...)` 줄을 공유 |
| `security not supported` | 5GHz 전용이거나 WPA3 전용 설정. 2.4GHz WPA2로 |
| 설정 페이지가 자동으로 안 뜸 | 폰의 "인터넷 없음" 알림을 눌러 보거나 `http://192.168.4.1` 직접 입력 |

## 공유할 것

1. 2번 성공 화면 사진
2. 재부팅 후 자동 연결됐는지
3. 핫스팟에서 설정 페이지가 자동으로 떴는지 (폰 기종)
