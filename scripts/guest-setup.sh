#!/bin/sh
#
# Run INSIDE the Alpine guest (as root) once after installation.
# Installs the toolchain and kernel headers needed to build the stages.
#
#   sh guest-setup.sh            # install packages
#   sh guest-setup.sh --mount    # also mount the 9p share at /mnt/playground
#                                # (VM must be started with scripts/run-qemu.sh --share)

set -eu

# Alpine kernel flavours: 6.12.x-0-lts -> linux-lts-dev, 6.12.x-0-virt -> linux-virt-dev
flavour="$(uname -r | sed 's/.*-//')"

apk update
apk add build-base "linux-${flavour}-dev" pciutils kmod

if [ ! -e "/lib/modules/$(uname -r)/build" ]; then
	echo "WARNING: /lib/modules/$(uname -r)/build is missing." >&2
	echo "The installed headers do not match the running kernel;" >&2
	echo "run 'apk upgrade linux-${flavour}' and reboot." >&2
fi

if [ "${1:-}" = "--mount" ]; then
	modprobe 9pnet_virtio 2>/dev/null || true
	mkdir -p /mnt/playground
	mount -t 9p -o trans=virtio,version=9p2000.L playground /mnt/playground
	echo "repository mounted at /mnt/playground"
	echo "to mount on every boot add to /etc/fstab:"
	echo "  playground /mnt/playground 9p trans=virtio,version=9p2000.L,nofail 0 0"
fi
