#!/usr/bin/env bash
# setup_env.sh — One-command environment setup for Ubuntu / Debian / WSL / Codespaces

set -euo pipefail

echo "[SETUP] Installing bare-metal x86_64 OS build & QEMU/OVMF test tools..."

if command -v apt-get >/dev/null 2>&1; then
    sudo apt-get update
    sudo apt-get install -y \
        build-essential clang lld nasm binutils \
        qemu-system-x86 ovmf mtools dosfstools gdisk parted gdb git
else
    echo "[WARN] apt-get not found. Install manually: clang lld nasm qemu-system-x86_64 ovmf mtools dosfstools gdisk gdb"
    exit 1
fi

chmod +x test_qemu.sh mk_nvme_img.sh setup_env.sh 2>/dev/null || true
echo "[OK] Environment ready. Copy the Starter Prompt from AGENTS.md to begin Milestone 1!"
