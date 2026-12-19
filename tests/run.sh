#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
options=(-std=c++17 -O2 -ffp-contract=off -pthread -Wall -Wextra -Werror)
if [[ "${SANITIZE:-0}" == 1 ]]; then
 options+=(-fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all -no-pie -g)
fi
for source in tests/*_test.cpp; do
 "${HOST_CXX:-g++}" "${options[@]}" "$source" -o "$tmp/test"
 "$tmp/test"
done
