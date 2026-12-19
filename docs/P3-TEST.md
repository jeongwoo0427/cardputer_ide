# P3 실기 테스트 — WebAssembly 앱 실행

P3 목표: 브라우저에서 컴파일할 C 앱(WebAssembly)을 카드퓨터가 실행할 수 있는지 확인한다. 웹 IDE를 만들기 전 마지막 기술 검증이다.

## 준비 (SD카드)

`cide-p3.zip`을 풀어서 `cide` 폴더를 SD카드 맨 위에 덮어쓴다.

```
CardputerIDE/
├─ cardputer_ide.bin      # v0.4.0-p3
├─ wifi.txt.example
└─ apps/
   ├─ selftest.wasm      # C → WebAssembly 자가 테스트
   ├─ crash.wasm         # 일부러 죽는 앱 (플랫폼이 살아남는지 확인)
   └─ hello.elf          # 네이티브 ELF (P1)
```

`CardputerIDE/wifi.txt`가 있으면 Wi‑Fi도 연결된다 (없어도 테스트는 된다).

## 설치와 확인

1. Launcher로 `CardputerIDE/cardputer_ide.bin`을 설치한다.
2. 부팅 후 상태 화면이 뜨면 두 앱이 자동으로 차례로 실행된다.

기대 결과:

- **백라이트가 3번 깜빡이고, 잠깐 꺼졌다 다시 켜진다.** 앞의 3번은 `gpio_set_level`, 마지막은 `REG_WRITE`로 레지스터를 직접 쓴 것.
- 화면 아래쪽:

```
selftest: rc=0 used ..K      ← 초록: 4개 검사 모두 통과
crash: memory access out of…  ← 초록: 앱만 멈추고 플랫폼은 정상
```

- 화면이 계속 갱신되면(`up …s` 숫자가 오름) 플랫폼이 살아 있는 것.

## 공유할 것

1. 화면 사진 (selftest, crash 두 줄 포함)
2. 가능하면 시리얼 로그: `pf_wasm`, `selftest:` 줄들 — 특히 `heap ... -> ...` (WebAssembly 앱이 쓰는 메모리)
