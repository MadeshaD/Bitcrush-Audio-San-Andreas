#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")"
extra=()
if [[ -n "${LINK_MAP:-}" ]]; then extra+=("-Wl,-Map,$LINK_MAP"); fi
"${CXX:-i686-w64-mingw32-g++}" -std=c++17 -O2 -msse2 -mstackrealign -mfpmath=sse -ffp-contract=off \
  -Wall -Wextra -Werror -fno-exceptions -fno-rtti -fno-unwind-tables -fno-asynchronous-unwind-tables \
  -shared -static -s src/plugin.cpp -o BitcrushAudio.SA.asi -lole32 -luuid -lksuser \
  "${extra[@]}" -Wl,--kill-at,--gc-sections,--no-insert-timestamp
