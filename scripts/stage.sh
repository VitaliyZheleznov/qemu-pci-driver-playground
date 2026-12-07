#!/bin/sh
#
# Build / load / test a stage. Run INSIDE the guest.
#
#   scripts/stage.sh build  09     # build edu.ko and the userspace tests
#   scripts/stage.sh load   09     # unload any previous edu module, insmod this one
#   scripts/stage.sh test   09     # run ./edu_test (and the fork tests, if present)
#   scripts/stage.sh unload        # rmmod edu
#   scripts/stage.sh clean  09
#   scripts/stage.sh all    09     # build + load + test
#
# The stage can be given as a number (09) or a directory name (09-dma-polling).

set -eu

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"

die() { echo "$*" >&2; exit 1; }

stage_dir() {
	[ -n "${1:-}" ] || die "stage number required"
	for d in "$REPO_ROOT"/stages/"$1"*; do
		[ -d "$d" ] && { echo "$d"; return; }
	done
	die "stage not found: $1"
}

do_build() {
	dir="$(stage_dir "$1")"
	make -C "$dir"
	for src in "$dir"/edu_test*.c; do
		[ -e "$src" ] || continue
		gcc -Wall -Wextra -O2 -o "${src%.c}" "$src"
	done
}

do_unload() {
	if lsmod | grep -q '^edu '; then
		rmmod edu
	fi
}

do_load() {
	dir="$(stage_dir "$1")"
	[ -f "$dir/edu.ko" ] || die "$dir/edu.ko not built, run: $0 build $1"
	do_unload
	insmod "$dir/edu.ko"
	dmesg | tail -n 20
}

do_test() {
	dir="$(stage_dir "$1")"
	found=0
	for bin in "$dir"/edu_test "$dir"/edu_test_fork "$dir"/edu_test_fork2; do
		[ -x "$bin" ] || continue
		found=1
		echo "=== $(basename "$bin")"
		"$bin" || echo "!!! $(basename "$bin") exited with $?"
	done
	[ "$found" = 1 ] || echo "stage has no userspace tests (look at dmesg)"
	dmesg | tail -n 20
}

do_clean() {
	dir="$(stage_dir "$1")"
	make -C "$dir" clean
	rm -f "$dir"/edu_test "$dir"/edu_test_fork "$dir"/edu_test_fork2
}

cmd="${1:-}"
[ $# -gt 0 ] && shift

case "$cmd" in
build) do_build "$@" ;;
load) do_load "$@" ;;
test) do_test "$@" ;;
unload) do_unload ;;
clean) do_clean "$@" ;;
all) do_build "$@" && do_load "$@" && do_test "$@" ;;
*) sed -n '2,/^$/s/^# \{0,1\}//p' "$0"; exit 1 ;;
esac
