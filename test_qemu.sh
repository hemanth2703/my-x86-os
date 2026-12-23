#!/usr/bin/env bash
# test_qemu.sh — Headless QEMU + OVMF Automated Verification Harness

set -euo pipefail

MODE="basic"
EXPECT=""
TIMEOUT_SEC=8
ESP_IMG="build/esp.img"
NVME_IMG="build/nvme.img"
CPUS=""
INTERACTIVE=0

usage() {
    cat <<EOF
Usage: $0 [options]
  --mode <basic|smp-xapic|smp-x2apic|nvme|full>  Hardware profile (default: basic)
  --expect "<token>"                             Required serial output string for PASS
  --timeout <seconds>                            Max boot runtime before kill (default: 8)
  --esp <path>                                   UEFI ESP FAT32 image (default: build/esp.img)
  --nvme <path>                                  NVMe GPT disk image (default: build/nvme.img)
  --cpus <n>                                     Override vCPU count
  --interactive                                  Attach interactive stdio (no timeout/grep)
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --mode)        MODE="$2"; shift 2 ;;
        --expect)      EXPECT="$2"; shift 2 ;;
        --timeout)     TIMEOUT_SEC="$2"; shift 2 ;;
        --esp)         ESP_IMG="$2"; shift 2 ;;
        --nvme)        NVME_IMG="$2"; shift 2 ;;
        --cpus)        CPUS="$2"; shift 2 ;;
        --interactive) INTERACTIVE=1; shift ;;
        -h|--help)     usage; exit 0 ;;
        *)             echo "[ERROR] Unknown argument: $1"; usage; exit 2 ;;
    esac
done

find_ovmf() {
    local candidates=(
        "/usr/share/OVMF/OVMF_CODE_4M.fd:/usr/share/OVMF/OVMF_VARS_4M.fd"
        "/usr/share/OVMF/OVMF_CODE.fd:/usr/share/OVMF/OVMF_VARS.fd"
        "/usr/share/edk2/x64/OVMF_CODE.4m.fd:/usr/share/edk2/x64/OVMF_VARS.4m.fd"
        "/usr/share/edk2/x64/OVMF_CODE.fd:/usr/share/edk2/x64/OVMF_VARS.fd"
        "/usr/share/edk2/ovmf/OVMF_CODE.fd:/usr/share/edk2/ovmf/OVMF_VARS.fd"
        "/usr/share/ovmf/OVMF.fd:"
        "/opt/homebrew/share/qemu/edk2-x86_64-code.fd:/opt/homebrew/share/qemu/edk2-i386-vars.fd"
        "/usr/local/share/qemu/edk2-x86_64-code.fd:/usr/local/share/qemu/edk2-i386-vars.fd"
    )
    for pair in "${candidates[@]}"; do
        local code="${pair%%:*}"
        local vars="${pair#*:}"
        if [[ -f "$code" ]]; then
            OVMF_CODE="$code"
            OVMF_VARS="$vars"
            return 0
        fi
    done
    echo "[ERROR] Could not find OVMF firmware. Run ./setup_env.sh first." >&2
    exit 1
}

OVMF_CODE=""
OVMF_VARS=""
find_ovmf

if [[ ! -f "$ESP_IMG" ]]; then
    echo "[ERROR] ESP image not found: $ESP_IMG (run 'make disk' first)" >&2
    exit 1
fi

mkdir -p build
SERIAL_LOG="build/serial.log"
DEBUG_LOG="build/qemu_debug.log"
LOCAL_VARS="build/OVMF_VARS.fd"

QEMU_ARGS=(
    -machine q35
    -m 512M
    -net none
    -no-reboot
    -no-shutdown
)

if [[ -n "$OVMF_VARS" && -f "$OVMF_VARS" ]]; then
    cp -f "$OVMF_VARS" "$LOCAL_VARS"
    QEMU_ARGS+=(
        -drive "if=pflash,format=raw,readonly=on,file=$OVMF_CODE"
        -drive "if=pflash,format=raw,file=$LOCAL_VARS"
    )
else
    QEMU_ARGS+=(-bios "$OVMF_CODE")
fi

QEMU_ARGS+=(-drive "if=ide,format=raw,file=$ESP_IMG")

case "$MODE" in
    basic)
        QEMU_ARGS+=(-cpu qemu64 -smp "${CPUS:-1}")
        ;;
    smp-xapic)
        QEMU_ARGS+=(-cpu "qemu64,-x2apic" -smp "${CPUS:-4}")
        ;;
    smp-x2apic)
        QEMU_ARGS+=(-cpu "max,+x2apic" -smp "${CPUS:-4}")
        ;;
    nvme)
        [[ -f "$NVME_IMG" ]] || ./mk_nvme_img.sh "$NVME_IMG"
        QEMU_ARGS+=(
            -cpu qemu64 -smp "${CPUS:-1}"
            -drive "file=$NVME_IMG,format=raw,if=none,id=nvm0"
            -device "nvme,serial=OSDEV001,drive=nvm0"
        )
        ;;
    full)
        [[ -f "$NVME_IMG" ]] || ./mk_nvme_img.sh "$NVME_IMG"
        QEMU_ARGS+=(
            -cpu "max,+x2apic" -smp "${CPUS:-4}"
            -drive "file=$NVME_IMG,format=raw,if=none,id=nvm0"
            -device "nvme,serial=OSDEV001,drive=nvm0"
        )
        ;;
    *)
        echo "[ERROR] Unknown mode: $MODE" >&2
        usage
        exit 2
        ;;
esac

if [[ "$INTERACTIVE" -eq 1 ]]; then
    echo "[INFO] Launching interactive QEMU ($MODE). Press Ctrl-A then X to quit."
    exec qemu-system-x86_64 "${QEMU_ARGS[@]}" -nographic -serial mon:stdio
fi

rm -f "$SERIAL_LOG" "$DEBUG_LOG"
echo "[TEST] mode=$MODE timeout=${TIMEOUT_SEC}s expect='${EXPECT:-<none>}'"

set +e
timeout --foreground "${TIMEOUT_SEC}s" \
    qemu-system-x86_64 "${QEMU_ARGS[@]}" \
    -display none \
    -serial "file:$SERIAL_LOG" \
    -d int,cpu_reset \
    -D "$DEBUG_LOG" >/dev/null 2>&1
QEMU_RC=$?
set -e

if [[ "$QEMU_RC" -ne 0 && "$QEMU_RC" -ne 124 ]]; then
    echo "[FAIL] QEMU exited abnormally (code=$QEMU_RC)"
    exit 1
fi

echo "---- Serial Output ($SERIAL_LOG) ----"
if [[ -f "$SERIAL_LOG" ]]; then
    cat "$SERIAL_LOG"
else
    echo "<empty>"
fi
echo "-------------------------------------"

FAILED=0

if [[ -f "$SERIAL_LOG" ]] && grep -Eq '(KERNEL PANIC|FATAL:|UNHANDLED EXCEPTION|#DF |#GP |#PF )' "$SERIAL_LOG"; then
    echo "[FAIL] Fatal exception or panic detected in serial log!"
    FAILED=1
fi

if [[ -f "$DEBUG_LOG" ]] && grep -qi "Triple fault" "$DEBUG_LOG"; then
    echo "[FAIL] CPU Triple Fault detected in $DEBUG_LOG!"
    tail -n 30 "$DEBUG_LOG"
    FAILED=1
fi

if [[ -n "$EXPECT" ]]; then
    if [[ -f "$SERIAL_LOG" ]] && grep -Fq "$EXPECT" "$SERIAL_LOG"; then
        echo "[OK] Found expected marker: $EXPECT"
    else
        echo "[FAIL] Missing expected marker: $EXPECT"
        FAILED=1
    fi
fi

if [[ "$FAILED" -ne 0 ]]; then
    echo "[FAIL] Verification failed. Inspect $SERIAL_LOG and $DEBUG_LOG."
    exit 1
fi

echo "[PASS] QEMU verification succeeded ($MODE)."
