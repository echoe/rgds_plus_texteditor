#!/bin/bash
# Builds the aarch64 binary with podman and puts everything to copy in dist/
set -e
cd "$(dirname "$0")"
IMAGE=${IMAGE:-docker.io/library/debian:bullseye}
mkdir -p dist/textedit
cp TextEdit.sh dist/
podman run --rm --platform linux/arm64 -v "$PWD":/src:Z -w /src "$IMAGE" bash -c '
  set -e
  export DEBIAN_FRONTEND=noninteractive
  # Debian 11 (bullseye) has been moved to archive.debian.org, so the stock mirrors now answer 404.
  if grep -q bullseye /etc/os-release 2>/dev/null; then
    for f in /etc/apt/sources.list /etc/apt/sources.list.d/*.list; do
      [ -f "$f" ] || continue
      sed -i "s|deb.debian.org|archive.debian.org|g; s|security.debian.org/debian-security|archive.debian.org/debian-security|g; s|security.debian.org|archive.debian.org|g; /bullseye-updates/d" "$f"
    done
    echo "Acquire::Check-Valid-Until \"false\";" > /etc/apt/apt.conf.d/99archive
  fi
  apt-get update
  apt-get install -y -qq build-essential libsdl2-dev fonts-dejavu-core
  g++ -std=c++17 -O2 textedit.cpp -o dist/textedit/textedit $(sdl2-config --cflags --libs)
  cp /usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf dist/textedit/font.ttf
'
echo "Done. Copy dist/TextEdit.sh and dist/textedit/ to roms/ports/"
