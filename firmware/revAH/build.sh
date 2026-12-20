#!/usr/bin/env bash
# OpenStu RevAH PCB 固件构建（ESP32-C6 RISC-V）
# 依赖：arduino-cli + esp32:esp32 4.0.0（RISC-V 工具链 esp-rv32）
#      额外板管理器地址：https://espressif.github.io/arduino-esp32/package_esp32_index.json
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
ACLI="${ARDUINO_CLI:-/home/user/tools/arduino-cli}"
OUT="${1:-$ROOT/out_esp32c6}"
mkdir -p "$OUT"
"$ACLI" compile --fqbn esp32:esp32:esp32c6:PartitionScheme=default_8MB --build-property "build.flash_size=8MB" --output-dir "$OUT" "$ROOT/homework"
echo "output: $OUT"
ls -l "$OUT"
