#!/usr/bin/env bash
#
# Run a Linux guest in QEMU with the EDU PCI device attached.
#
# Usage:
#   scripts/run-qemu.sh [options]
#
# Options:
#   -i, --image PATH     guest disk image (default: $IMAGE or images/alpine.qcow2)
#   -c, --cdrom PATH     attach an ISO and boot from it (guest installation)
#   -t, --topology T     where to put the EDU device:
#                          root   - directly on the root bus (default)
#                          bridge - behind pcie-root-port + pcie-pci-bridge (q35 only)
#                          none   - no EDU device at all
#   -m, --machine M      q35 (default) or pc
#   -a, --accel A        kvm or tcg (default: kvm if /dev/kvm is usable, else tcg)
#   -s, --share          share the repository into the guest via 9p (mount_tag=playground)
#   -p, --ssh-port N     forward host port N to guest port 22 (default: 2222, 0 = off)
#   -g, --gdb            start gdbstub on tcp::1234 (attach with: gdb vmlinux -ex 'target remote :1234')
#   -S, --stopped        start with the CPU stopped (use with --gdb)
#   -h, --help           show this help
#
# Environment overrides: QEMU (binary), MEM (default 1024), SMP (default 2),
# EXTRA_ARGS (appended verbatim to the QEMU command line).
#
# Leave QEMU with: Ctrl-a x.  Monitor: Ctrl-a c  (e.g. "info pci", "info qtree").

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

QEMU="${QEMU:-qemu-system-x86_64}"
MEM="${MEM:-1024}"
SMP="${SMP:-2}"
IMAGE="${IMAGE:-$REPO_ROOT/images/alpine.qcow2}"
CDROM=""
TOPOLOGY="root"
MACHINE="q35"
ACCEL=""
SHARE=0
SSH_PORT=2222
GDB=0
STOPPED=0

usage() { sed -n '2,/^$/s/^# \{0,1\}//p' "$0"; }

while [[ $# -gt 0 ]]; do
	case "$1" in
	-i | --image) IMAGE="$2"; shift 2 ;;
	-c | --cdrom) CDROM="$2"; shift 2 ;;
	-t | --topology) TOPOLOGY="$2"; shift 2 ;;
	-m | --machine) MACHINE="$2"; shift 2 ;;
	-a | --accel) ACCEL="$2"; shift 2 ;;
	-s | --share) SHARE=1; shift ;;
	-p | --ssh-port) SSH_PORT="$2"; shift 2 ;;
	-g | --gdb) GDB=1; shift ;;
	-S | --stopped) STOPPED=1; shift ;;
	-h | --help) usage; exit 0 ;;
	*) echo "unknown option: $1" >&2; usage >&2; exit 1 ;;
	esac
done

if [[ -z "$ACCEL" ]]; then
	if [[ -r /dev/kvm && -w /dev/kvm ]]; then ACCEL=kvm; else ACCEL=tcg; fi
fi

if [[ "$ACCEL" == kvm ]]; then
	CPU=host
else
	CPU=max
fi

if [[ ! -f "$IMAGE" ]]; then
	echo "disk image not found: $IMAGE" >&2
	echo "create one with: scripts/create-image.sh" >&2
	exit 1
fi

args=(
	-machine "$MACHINE"
	-accel "$ACCEL"
	-cpu "$CPU"
	-smp "$SMP"
	-m "$MEM"
	-drive "file=$IMAGE,format=qcow2"
	-display none
	-serial mon:stdio
)

if [[ -n "$CDROM" ]]; then
	args+=(-cdrom "$CDROM" -boot d)
fi

if [[ "$SSH_PORT" != 0 ]]; then
	args+=(-nic "user,hostfwd=tcp:127.0.0.1:${SSH_PORT}-:22")
else
	args+=(-nic user)
fi

case "$TOPOLOGY" in
root)
	# shellcheck disable=SC2054
	args+=(-device edu,id=edu0)
	;;
bridge)
	if [[ "$MACHINE" != q35 ]]; then
		echo "--topology bridge requires --machine q35" >&2
		exit 1
	fi
	# shellcheck disable=SC2054
	args+=(
		-device pcie-root-port,id=rp1,chassis=1,slot=1
		-device pcie-pci-bridge,id=pci_bridge,bus=rp1
		-device edu,id=edu0,bus=pci_bridge
	)
	;;
none) ;;
*)
	echo "unknown topology: $TOPOLOGY" >&2
	exit 1
	;;
esac

if [[ "$SHARE" == 1 ]]; then
	args+=(-virtfs "local,path=$REPO_ROOT,mount_tag=playground,security_model=mapped-xattr,id=playground")
fi

[[ "$GDB" == 1 ]] && args+=(-s)
[[ "$STOPPED" == 1 ]] && args+=(-S)

# shellcheck disable=SC2206
[[ -n "${EXTRA_ARGS:-}" ]] && args+=($EXTRA_ARGS)

set -x
exec "$QEMU" "${args[@]}"
