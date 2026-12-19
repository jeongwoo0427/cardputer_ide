#!/usr/bin/env bash
# CPX 0.8 설치: 중간 펌웨어(파이썬 없음) 굽기 -> 웹 IDE 업데이트 -> 정식 이미지를 SD에 올리기
# 그다음 카드퓨터 Launcher에서 cpx/cpx_platform.bin 을 Update 하면 끝.
set -euo pipefail
cd "$(dirname "$0")"
HOST="${CPX_HOST:-cardputer.local}"
AUTH=(); [[ -n "${CPX_PASS:-}" ]] && AUTH=(-H "X-CPX-Token: $CPX_PASS")
P="$(ls /dev/cu.usbmodem* 2>/dev/null | head -1 || true)"
[[ -n "$P" ]] || { echo "카드퓨터 USB 포트를 못 찾았어요. 케이블을 확인하세요."; exit 1; }
if lsof "$P" >/dev/null 2>&1; then echo "포트를 다른 프로그램이 쓰고 있어요 (Chrome 플래셔 탭 등). 닫고 다시 실행하세요."; lsof "$P"; exit 1; fi

echo "== 1/4 중간 펌웨어 굽기 ($P)"
esptool -p "$P" read-flash 0x8000 0xC00 /tmp/pt.bin
OFF=$(python3 -c '
import struct,os,sys
d=open("/tmp/pt.bin","rb").read();b=None
for i in range(0,len(d),32):
  m,t,s,o,z=struct.unpack_from("<HBBII",d,i)
  if m!=0x50AA:break
  l=d[i+12:i+28].split(b"\0")[0].decode()
  if t==0 and l.lower().startswith("cpx") and (b is None or z>b[1]):b=(o,z,l)
if not b or b[0]<0x10000 or os.path.getsize("cpx_platform_p8a.bin")>b[1]:sys.exit("no valid cpx partition")
print(hex(b[0]))')
echo "target: $OFF"
esptool -p "$P" -b 921600 write-flash "$OFF" cpx_platform_p8a.bin

echo "== 2/4 카드퓨터 재시작 기다리는 중 (Wi-Fi 연결까지)"
ok=""
for i in $(seq 1 60); do
  if curl -s -m 2 ${AUTH[@]+"${AUTH[@]}"} "http://$HOST/info" | grep -q '0.8.0'; then ok=1; break; fi
  sleep 2
done
[[ -n "$ok" ]] || { echo "카드퓨터에 접속이 안 돼요. cpx가 켜져 Wi-Fi에 붙었는지 확인 후 다시 실행하세요 (CPX_HOST=<ip> ./install.sh 도 가능)."; exit 1; }

echo "== 3/4 웹 IDE 업데이트 (SD: cpx/www)"
for f in app.js.gz worker.js.gz toolchain.bin.gz style.css.gz index.html.gz; do
  curl -sf -m 120 ${AUTH[@]+"${AUTH[@]}"} -T "www/$f" "http://$HOST/fs/cpx/www/$f" >/dev/null && echo "  $f"
done

echo "== 4/4 정식 이미지를 SD카드 cpx/cpx_platform.bin 으로 올리는 중 (약 2MB)"
curl -sf -m 300 ${AUTH[@]+"${AUTH[@]}"} -T cpx_platform_p8.bin "http://$HOST/fs/cpx/cpx_platform.bin" >/dev/null
curl -s -m 5 ${AUTH[@]+"${AUTH[@]}"} "http://$HOST/fs/cpx" | tr ',' '\n' | grep -q '"cpx_platform.bin"' && echo "  올라갔어요."

cat <<'MSG'

== 남은 한 단계 (카드퓨터에서)
  1. 카드퓨터를 재부팅하고 Launcher 화면으로 들어가요.
  2. SD -> cpx -> cpx_platform.bin 선택
  3. 메뉴에서 "Update ..." 를 고르세요. (없으면 "Install")
  4. cpx가 켜지면 새 아이콘 메뉴가 보여요. 그다음 ./test.sh 실행 결과를 Claude에게 붙여 주세요.
MSG
