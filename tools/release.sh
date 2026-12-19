#!/usr/bin/env bash
# Build everything and publish a release:
#   - site/latest/   firmware parts + web IDE + manifest.json (device updater) + install.json (web installer)
#   - gh-pages       installer page + latest/ (https://jeongwoo0427.github.io/cardputer_ide/)
#   - GitHub Release v<version> with the same files
# Usage: tools/release.sh [--no-publish]
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
REPO=jeongwoo0427/cardputer_ide
cd "$ROOT/firmware"
. ~/esp/esp-idf/export.sh >/dev/null 2>&1
idf.py build >/dev/null
VER=$(sed -n 's/.*PROJECT_VER "\([^"]*\)".*/\1/p' CMakeLists.txt)
cd "$ROOT/web" && node build.mjs >/dev/null
OUT=$(mktemp -d)/site; L=$OUT/latest
mkdir -p "$L/www"
B=$ROOT/firmware/build
cp "$B/bootloader/bootloader.bin" "$B/partition_table/partition-table.bin" "$B/ota_data_initial.bin" "$B/cardputer_ide.bin" "$L/"
cp "$ROOT"/web/dist/*.gz "$L/www/"
cp "$ROOT/tools/site/index.html" "$OUT/"
touch "$OUT/.nojekyll"
python3 - "$L" "$VER" <<'PY'
import hashlib, json, os, sys
L, ver = sys.argv[1], sys.argv[2]
def ent(p, name):
    d = open(p, 'rb').read()
    return {"file": name, "size": len(d), "sha256": hashlib.sha256(d).hexdigest()}
www = [ent(os.path.join(L, 'www', f), f) for f in sorted(os.listdir(os.path.join(L, 'www')))]
json.dump({"version": ver, "firmware": ent(os.path.join(L, 'cardputer_ide.bin'), 'cardputer_ide.bin'), "www": www},
          open(os.path.join(L, 'manifest.json'), 'w'), indent=1)
json.dump({"name": "CardputerIDE for Cardputer ADV", "version": ver, "new_install_prompt_erase": False,
           "builds": [{"chipFamily": "ESP32-S3", "parts": [
               {"path": "bootloader.bin", "offset": 0}, {"path": "partition-table.bin", "offset": 0x8000},
               {"path": "ota_data_initial.bin", "offset": 0xe000}, {"path": "cardputer_ide.bin", "offset": 0x10000}]}]},
          open(os.path.join(L, 'install.json'), 'w'), indent=1)
PY
echo "built $VER -> $OUT"
[ "${1:-}" = "--no-publish" ] && exit 0

# gh-pages: a single orphan commit (no history growth)
cd "$OUT" && git init -q -b gh-pages && git add -A && git -c user.name=cardputer-ide-release -c user.email=release@cardputer-ide commit -qm "CardputerIDE $VER"
git push -q -f "https://github.com/$REPO.git" gh-pages
echo "pages: https://jeongwoo0427.github.io/cardputer_ide/"

# GitHub release (tag v$VER) with the files
API=https://api.github.com/repos/$REPO
SHA=$(git -C "$ROOT" rev-parse HEAD)
RID=$(curl -s "$API/releases/tags/v$VER" | python3 -c 'import json,sys;print(json.load(sys.stdin).get("id",""))')
if [ -z "$RID" ]; then
  RID=$(curl -s -X POST -H "Content-Type: application/json" "$API/releases" -d "{\"tag_name\":\"v$VER\",\"target_commitish\":\"$SHA\",\"name\":\"CardputerIDE $VER\",\"body\":\"Install: https://jeongwoo0427.github.io/cardputer_ide/\"}" |
        python3 -c 'import json,sys;print(json.load(sys.stdin).get("id",""))')
fi
if [ -z "$RID" ]; then
  echo "GitHub Release not created (this token may not make releases). The site above is what"
  echo "installs and updates use; to archive this version, attach the files in $L to a release v$VER by hand."
  exit 0
fi
cd "$L" && tar czf "$OUT/www.tar.gz" -C "$L" www
for f in bootloader.bin partition-table.bin ota_data_initial.bin cardputer_ide.bin manifest.json install.json "$OUT/www.tar.gz"; do
  n=$(basename "$f")
  old=$(curl -s "$API/releases/$RID/assets" | python3 -c "import json,sys;print(next((a['id'] for a in json.load(sys.stdin) if a['name']=='$n'),''))")
  [ -n "$old" ] && curl -s -X DELETE "$API/releases/assets/$old" >/dev/null
  curl -s -X POST -H "Content-Type: application/octet-stream" --data-binary @"$f" \
    "https://uploads.github.com/repos/$REPO/releases/$RID/assets?name=$n" -o /dev/null -w "  $n %{http_code}\n"
done
echo "release: https://github.com/$REPO/releases/tag/v$VER"
