#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

KERNEL="${1:-build/kernel8.elf}"
LOG="${2:-build/boot.log}"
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
    -no-reboot >"${LOG}" 2>&1
status=$?
set -e

cat "${LOG}"

if [ "${status}" -ne 0 ] && [ "${status}" -ne 124 ]; then
    echo "QEMU exited unexpectedly with status ${status}" >&2
    exit "${status}"
fi

grep -q "KERNEL_SELF_TEST: PASS" "${LOG}"
grep -Fq "[TEST] timer: PASS" "${LOG}"
grep -q "smp: 4/4 CPUs online" "${LOG}"
grep -Fq "CONSOLE_SERVICE: READY" "${LOG}"
grep -Fq "FS_RPC_TEST: PASS" "${LOG}"
grep -Fq "USERSPACE_SERVICES_TEST: PASS" "${LOG}"
grep -q "entering idle loop" "${LOG}"
grep -Eq "preempts=[1-9][0-9]*" "${LOG}"
grep -Eq "ipis=[1-9][0-9]*" "${LOG}"
grep -Eq "reaped=8([^0-9]|$)" "${LOG}"
grep -Eq "kobjects=4([^0-9]|$)" "${LOG}"
grep -q "KERNEL_ALIVE" "${LOG}"
echo "BOOT_TEST: PASS"
