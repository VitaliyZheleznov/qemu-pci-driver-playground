#!/usr/bin/env bash
#
# Create an empty qcow2 disk and boot the installer ISO on it.
#
# Usage:
#   scripts/create-image.sh [ISO] [IMAGE] [SIZE]
#
# Defaults: ISO=iso/alpine.iso  IMAGE=images/alpine.qcow2  SIZE=8G
#
# Alpine: log in as root, run `setup-alpine`, choose disk "sda" (or "vda"),
# mode "sys". After installation run `poweroff` and start the VM with
# scripts/run-qemu.sh (without --cdrom).

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

ISO="${1:-$REPO_ROOT/iso/alpine.iso}"
IMAGE="${2:-$REPO_ROOT/images/alpine.qcow2}"
SIZE="${3:-8G}"

if [[ ! -f "$ISO" ]]; then
	echo "ISO not found: $ISO" >&2
	echo "download the 'virtual' x86_64 ISO from https://alpinelinux.org/downloads/" >&2
	exit 1
fi

if [[ -e "$IMAGE" ]]; then
	echo "image already exists, refusing to overwrite: $IMAGE" >&2
	exit 1
fi

mkdir -p "$(dirname "$IMAGE")"
qemu-img create -f qcow2 "$IMAGE" "$SIZE"

exec "$REPO_ROOT/scripts/run-qemu.sh" --image "$IMAGE" --cdrom "$ISO" --topology none
