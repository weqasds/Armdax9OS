#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

KERNEL="${1:-build/kernel8.elf}"
TIMEOUT="${QEMU_TIMEOUT:-8}"

set +e
timeout --foreground "${TIMEOUT}s" qemu-system-aarch64 \
    -M raspi3b \
    -smp 4 \
    -m 1024 \
    -kernel "${KERNEL}" \
    -display none \
    -monitor none \
    -serial stdio \
    -no-reboot
status=$?
set -e

# timeout is the normal way to stop an idle kernel.
if [ "${status}" -eq 124 ] || [ "${status}" -eq 0 ]; then
    exit 0
fi
exit "${status}"
