#!/bin/bash
HERE="$(cd "$(dirname "$0")" && pwd)"; cd "$HERE/textedit" || exit 1
exec > log.txt 2>&1
for f in gamecontrollerdb.txt "$HERE/fmvoice/gamecontrollerdb.txt" "$HERE/PortMaster/gamecontrollerdb.txt"; do [ -f "$f" ] && { export TE_GCDB="$f"; break; }; done
ARGS=""
if [ -f /usr/libexec/banana/one-panel ] || grep -qis banana /etc/os-release; then
  export SDL_VIDEODRIVER=evdev SDL_BANANA_PANELS="${TE_PANELS:-side}" SDL_RENDER_DRIVER=software
  ARGS="--native"
  if [ -f /usr/libexec/banana/one-panel ]; then . /usr/libexec/banana/one-panel; one_panel_dark top; one_panel_restore; fi
fi
chmod +x ./textedit 2>/dev/null
./textedit $ARGS
