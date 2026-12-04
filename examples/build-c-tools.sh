#!/usr/bin/env bash
# 编译 examples/ 下的 C 子集工具（每个目录需含 main.c + capability.conf）。
# 入口名取自 capability.conf 的 name 字段。
set -e
cd "$(dirname "$0")/.."
J=./jinvia
for c in examples/*/main.c; do
  d=$(dirname "$c")
  [ -f "$d/capability.conf" ] || continue
  name=$(sed -n 's/^name:[[:space:]]*//p' "$d/capability.conf" | head -1)
  [ -n "$name" ] || { echo "skip $d: no name"; continue; }
  "$J" cc --entry "$name" "$c" "$d/main.jcbasm"
  "$J" asm "$d/main.jcbasm" "$d/main.jcb"
  echo "  -> $d"
done
echo "done."
