#!/bin/bash
# Install the missing build tools (Arch). Asks for your sudo password.
set -euo pipefail
sudo pacman -S --needed aarch64-linux-gnu-gcc github-cli rsync cpio
yay -S --needed apfs-fuse-git hfsprogs
sudo modprobe hfsplus
