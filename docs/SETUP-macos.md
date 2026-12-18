# macOS 개발 환경 준비 (M0)

## 1. 기본 도구

```sh
xcode-select --install
brew install cmake ninja dfu-util python3
```

## 2. ESP-IDF v5.5.7 설치

```sh
mkdir -p ~/esp && cd ~/esp
git clone -b v5.5.7 --recursive https://github.com/espressif/esp-idf.git
cd esp-idf
./install.sh esp32s3
```

`~/.zshrc`에 단축 명령을 추가한다:

```sh
alias get_idf='. $HOME/esp/esp-idf/export.sh'
```

새 터미널에서 `get_idf`를 실행하면 `idf.py`, `esptool.py`를 쓸 수 있다.

## 3. 빌드 확인

```sh
git clone https://github.com/jeongwoo0427/cardputer-elf-host.git
cd cardputer-elf-host/firmware
get_idf
idf.py set-target esp32s3     # 처음 한 번
idf.py build
```

결과물: `firmware/build/cpx_platform.bin` (Launcher에 설치할 앱 이미지)

> **`idf.py flash`는 쓰지 않는다.** 부트로더와 파티션 테이블을 덮어써서 Launcher가 지워진다.

## 4. nvim + clangd

`idf.py build`를 한 번 하면 `firmware/build/compile_commands.json`이 생긴다. 저장소의 `firmware/.clangd`가 그 파일을 가리키고, clangd가 모르는 GCC 전용 플래그를 제거한다.

- nvim LSP 설정에서 clangd를 켜면 `firmware/` 아래 C 파일에서 정의 이동, 자동완성, 오류 표시가 된다.
- 표준 헤더를 못 찾는다는 경고가 남으면 Espressif의 clang을 설치해서 쓴다:
  `python $IDF_PATH/tools/idf_tools.py install esp-clang` 후, nvim의 clangd 경로를 `~/.espressif/tools/esp-clang/*/esp-clang/bin/clangd`로 지정한다.

## 5. 플래시 백업 (선택)

Launcher로 설치하는 것만으로 보통 충분하다. Launcher에 계속 쓸 다른 펌웨어가 깔려 있다면, 혹시 파티션이 바뀌어 지워질 때를 대비해 해 둔다.

1. Cardputer의 **G0 버튼을 누른 채** USB-C를 꽂는다 (다운로드 모드).
2. `get_idf` 후 저장소 루트에서 `tools/backup.sh`를 실행한다 (약 2분).
3. 케이블을 뺐다 다시 꽂으면 평소처럼 부팅된다.

백업 파일은 `backups/`에 저장되고 git에는 올라가지 않는다. 복원 방법은 스크립트 상단 주석에 있다.

## 6. 시리얼 로그 보기

```sh
cd firmware && get_idf
idf.py -p /dev/cu.usbmodem* monitor     # 종료: Ctrl-]
```

`firmware/` 안에서 실행해야 크래시 주소가 소스 줄 번호로 변환된다. 모니터를 열면 기기가 리셋될 수 있다. 그러면 Launcher 시작 화면을 거쳐 설치된 앱이 다시 실행된다.
