# P0 실기 테스트

P0 목표: 플랫폼이 Launcher로 설치되고 ADV에서 부팅되는지 확인한다. 동시에 P1에 필요한 정보(파티션, 메모리, 화면 방향, I2C, SD)를 모은다.

## 준비

- M0 완료: ESP-IDF 설치 (플래시 백업은 선택 — Launcher에 지키고 싶은 펌웨어가 있으면 권장)
- FAT32로 포맷된 microSD (MBR 방식)
- `cardputer_ide.bin`: 직접 빌드(`firmware/build/cardputer_ide.bin`)하거나 전달받은 파일을 쓴다

## 설치

1. SD카드에 `cide` 폴더를 만들고 `cardputer_ide.bin`을 복사한다.
2. SD를 Cardputer에 넣고 켠다.
3. Launcher 시작 화면에서 **Enter**를 눌러 Launcher 메뉴로 들어간다.
4. SD → `CardputerIDE/cardputer_ide.bin` 선택 → 설치.
5. 설치가 끝나면 기기가 재부팅되고 플랫폼이 실행된다.

Launcher로 돌아가려면 전원을 다시 켜고, 시작 화면에서 Enter를 누른다. 아무것도 누르지 않으면 설치된 플랫폼이 자동 실행된다.

## 화면 확인

**1) 방향 테스트 화면 (3초)**

- 빨간 선이 화면 맨 위와 맨 아래에 붙어 있는가
- 초록 선이 맨 왼쪽과 맨 오른쪽에 붙어 있는가
- `TL`이 왼쪽 위, `BR`이 오른쪽 아래에 있는가
- 글자가 거울처럼 뒤집히지 않았는가
- 화면 가장자리에 쓰레기 픽셀 줄이 없는가

**2) 상태 화면**

```
CARDPUTERIDE
v0.0.1-p0  P0 diag
part <이름> <크기>K         ← Launcher가 넣어준 파티션
  @0x...... flash 8MB
heap ...K max ...K        ← 남는 메모리
exec ...K max ...K mp:off ← ELF 앱이 올라갈 메모리
i2c 18 34 69              ← 초록이면 정상
sd  ...MB .. items        ← 초록이면 정상
uptime ..s
```

## 로그 수집

Cardputer를 Mac에 USB로 연결한 상태에서:

```sh
cd firmware && get_idf
idf.py -p /dev/cu.usbmodem* monitor
```

부팅부터 `P0 diagnostics done` 줄까지 전체 로그를 복사한다.

## 공유할 것

1. 방향 테스트 화면 사진
2. 상태 화면 사진
3. 시리얼 로그 전체
4. 문제가 있었다면 어느 단계에서 어떻게 됐는지

## 화면이 이상할 때

`idf.py menuconfig` → `Platform: LCD orientation`에서 바꿀 수 있다.

| 증상 | 조정 |
|---|---|
| 좌우가 뒤집힘 | Mirror X 토글 |
| 상하가 뒤집힘 | Mirror Y 토글 |
| 가장자리에 줄무늬, 선이 잘림 | Column/Row offset (40/53 근처, ±1~2씩) |
| 색이 반전됨 (검정 배경이 흰색) | Invert colors 토글 |

바꾼 뒤 `idf.py build`로 다시 빌드하고 Launcher로 재설치한다. 사진만 보내주셔도 제가 값을 잡아 드린다.
