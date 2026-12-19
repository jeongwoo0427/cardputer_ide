# 앱

앱 한 개 = SD카드 `CardputerIDE/apps/<이름>.wasm` 또는 `.elf` 파일 하나. 같은 이름이면 `.wasm`이 우선이다.

- **C (WebAssembly)**: `apps/<이름>/main.c` 하나. `sdk/c/include`의 ESP-IDF 모양 헤더를 쓴다. `tools/wasmcc <이름>` → `build/<이름>.wasm` (웹 IDE는 같은 컴파일러를 브라우저에서 실행)
- **C (네이티브 ELF)**: ESP-IDF 프로젝트. `cide build <이름>` → `build/<이름>.app.elf`

| 앱 | 내용 |
|---|---|
| `_template/` | `cide new <이름>`이 복사하는 템플릿 |
| `selftest/` | P3 자가 테스트 (WebAssembly): GPIO·레지스터·타이밍·CRC 검사 |
| `crash/` | P3: 포인터로 레지스터를 쓰면 앱만 멈추는지 확인 (WebAssembly) |
| `hello/` | P1 검증용 (ELF). 인자 출력, 힙 조회, 백라이트(G38) 3번 깜빡임, `main()`에서 42 반환 |

## 규칙

- `sdkconfig.defaults`의 tick rate 등은 플랫폼과 같아야 한다 (예: `pdMS_TO_TICKS`가 컴파일 시점 값으로 계산됨).
- 앱이 호출할 수 있는 함수는 플랫폼이 export한 것뿐이다. 목록은 `firmware/components/pf_loader/pf_loader.c`의 심볼 표와 elf_loader 기본 libc 표.
- export되지 않은 함수를 쓰면 로드 단계에서 실패한다. 필요하면 플랫폼에 추가한다.
