#!/usr/bin/env bash
# Cross-build Cliente CalDAV Nativo (MinGW-w64 + NSIS) on Linux or MSYS2.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT/native"
make clean
make -j"$(nproc 2>/dev/null || echo 2)"
mkdir -p "$ROOT/dist"
cp -f build-mingw/ClienteCalDAV.exe "$ROOT/dist/Cliente-CalDAV-Nativo-Portable.exe"
makensis -DOUTFILE="$ROOT/dist/Cliente-CalDAV-Nativo-Setup.exe" \
         -DSOURCE_EXE="$ROOT/native/build-mingw/ClienteCalDAV.exe" \
         installer/cliente-caldav.nsi
(
  cd "$ROOT/dist"
  sha256sum Cliente-CalDAV-Nativo-Portable.exe Cliente-CalDAV-Nativo-Setup.exe > SHA256.txt
)
ls -la "$ROOT/dist"
file "$ROOT/dist"/*
