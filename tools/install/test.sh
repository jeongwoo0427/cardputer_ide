#!/usr/bin/env bash
# CardputerIDE 0.8 check: Python run / module import / error line / stop + the SD-wide file API. Paste the output to Claude.
HOST="${CIDE_HOST:-cardputer-ide.local}"; H="http://$HOST"
A=(); [[ -n "${CIDE_PASS:-}" ]] && A=(-H "X-CIDE-Token: $CIDE_PASS")
c() { curl -s -m 10 ${A[@]+"${A[@]}"} "$@"; }
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
put() { cat > "$T/body"; c -T "$T/body" "$@"; }   # the device does not take chunked uploads
run() { E=$(c $H/info | python3 -c "import json,sys;print(json.load(sys.stdin)['log_end'])")
  c -X POST $H/run/$1 >/dev/null; for i in $(seq 1 ${2:-20}); do sleep 0.5; c $H/info | grep -q '"state":"idle"' && break; done
  c "$H/log?since=$E"; }
c $H/info; echo; echo "== auth"; c $H/auth; echo
echo "== SD root"; c $H/fs | head -c 400; echo
printf '#@cide-bundle 1\n#@cide-module util.py\nimport time\ndef hi(n):\n    return "hi %%d from util" %% n\ndef bad():\n    return nope\n#@cide-module main.py\nimport util, gpio, time\nprint(util.hi(7))\ngpio.config(38, gpio.MODE_OUTPUT)\nfor i in range(6):\n    gpio.set_level(38, i %% 2)\n    time.sleep_ms(150)\ngpio.set_level(38, 1)\nprint("done", time.ticks_ms())\nutil.bad()\n' | put "$H/apps/pybundle?type=py" >/dev/null
echo "== run pybundle (util.py line 7 NameError expected at end)"; run pybundle
printf 'n = 0\nwhile True:\n    n += 1\n' | put "$H/apps/pyloop?type=py" >/dev/null
echo "== run pyloop, stop after 2 s"; E=$(c $H/info | python3 -c "import json,sys;print(json.load(sys.stdin)['log_end'])")
c -X POST $H/run/pyloop >/dev/null; sleep 2; c -X POST $H/stop >/dev/null; sleep 2; c "$H/log?since=$E"
echo "== fs: mkdir / put non-ASCII name / rename / delete"
c -X PUT "$H/fs/CardputerIDE/t%20est?mkdir=1" -o /dev/null -w "%{http_code} "
printf 'héllo' | put "$H/fs/CardputerIDE/t%20est/caf%C3%A9.txt" -o /dev/null -w "%{http_code} "
c -X POST "$H/fs/CardputerIDE/t%20est/caf%C3%A9.txt?to=CardputerIDE/t%20est/b.txt" -o /dev/null -w "%{http_code} "
c "$H/fs/CardputerIDE/t%20est/b.txt"; echo
c -X DELETE "$H/fs/CardputerIDE/t%20est?recursive=1" -o /dev/null -w "%{http_code}\n"
for a in pybundle pyloop; do c -X DELETE "$H/fs/CardputerIDE/apps/$a.py" >/dev/null; done
c $H/info; echo
