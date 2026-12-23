#!/usr/bin/env bash
# mk_nvme_img.sh — Creates a 64 MiB GPT + FAT32 NVMe test disk image

set -euo pipefail

OUT_IMG="${1:-build/nvme.img}"
mkdir -p "$(dirname "$OUT_IMG")"

rm -f "$OUT_IMG"
dd if=/dev/zero of="$OUT_IMG" bs=1M count=64 status=none

if command -v sgdisk >/dev/null 2>&1; then
    sgdisk -Z "$OUT_IMG" >/dev/null 2>&1 || true
    sgdisk -o -n 1:2048:0 -t 1:0700 -c 1:"OSDATA" "$OUT_IMG" >/dev/null
elif command -v parted >/dev/null 2>&1; then
    parted -s "$OUT_IMG" mklabel gpt
    parted -s "$OUT_IMG" mkpart OSDATA fat32 1MiB 100%
else
    echo "[ERROR] Neither 'sgdisk' nor 'parted' found. Run ./setup_env.sh." >&2
    exit 1
fi

PART_IMG="${OUT_IMG}.part"
dd if=/dev/zero of="$PART_IMG" bs=1M count=62 status=none
mkfs.fat -F 32 -n "OSDATA" "$PART_IMG" >/dev/null

TMP_TXT="$(mktemp)"
printf "Hello from bare-metal PCIe NVMe + GPT + FAT32!\n" > "$TMP_TXT"
mcopy -i "$PART_IMG" "$TMP_TXT" ::/HELLO.TXT
rm -f "$TMP_TXT"

dd if="$PART_IMG" of="$OUT_IMG" bs=512 seek=2048 conv=notrunc status=none
rm -f "$PART_IMG"

echo "[OK] Created 64 MiB GPT + FAT32 NVMe test disk: $OUT_IMG"
