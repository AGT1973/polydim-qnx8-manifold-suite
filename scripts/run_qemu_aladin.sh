#!/usr/bin/env bash
set -u
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
IFS_IMG="${ROOT}/qnx_image/polydim_qnx8.ifs"
OUT_LOG="${ROOT}/docs/qnx8_live_run.jsonl"

KVM_ARGS="-cpu Haswell"
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    KVM_ARGS="-enable-kvm -cpu host"
fi

echo "[QEMU] Booting QNX 8.0 Neutrino SMP (${IFS_IMG}) | ACCEL=${KVM_ARGS}"
timeout 25 qemu-system-x86_64 ${KVM_ARGS} -machine q35 -m 1G -smp 2 -nographic -no-reboot -kernel "${IFS_IMG}" > "${OUT_LOG}" 2> "${ROOT}/docs/qnx8_qemu_stderr.log"
RC=$?
echo "[QEMU] Finished RC=${RC} | Log bytes=$(wc -c < "${OUT_LOG}")"
echo "=== HEAD ==="
head -n 35 "${OUT_LOG}"
echo "=== TAIL ==="
tail -n 30 "${OUT_LOG}"
