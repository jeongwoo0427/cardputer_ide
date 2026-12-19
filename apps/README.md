# ELF 앱

각 폴더가 하나의 ESP-IDF 프로젝트이고, 빌드하면 `build/<이름>.app.elf`가 나온다. 플랫폼이 SD카드의 `cpx/apps/<이름>.elf`를 불러와 실행한다.

| 앱 | 내용 |
|---|---|
| `_template/` | `cpx new <이름>`이 복사하는 템플릿 |
| `hello/` | P1 검증용. 인자 출력, 힙 조회, 백라이트(G38) 3번 깜빡임, `main()`에서 42 반환 |

## 규칙

- `sdkconfig.defaults`의 tick rate 등은 플랫폼과 같아야 한다 (예: `pdMS_TO_TICKS`가 컴파일 시점 값으로 계산됨).
- 앱이 호출할 수 있는 함수는 플랫폼이 export한 것뿐이다. 목록은 `firmware/components/pf_loader/pf_loader.c`의 심볼 표와 elf_loader 기본 libc 표.
- export되지 않은 함수를 쓰면 로드 단계에서 실패한다. 필요하면 플랫폼에 추가한다.
