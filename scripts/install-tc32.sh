#!/usr/bin/env bash
#
# install-tc32.sh - install the original Telink TC32 1.3 toolchain.
#
# This is the package the upstream v1.0.10 binaries were built with
# (GCC 4.5.1-tc32-1.3, binutils 2.20). It is a Windows toolchain: run this
# script in Git Bash / MSYS, not in WSL.
#
# The archive is fetched from Telink, verified against a published SHA-256 and
# extracted. Two environment-only adjustments are applied (no compiler or flag
# is modified): the flattened tc32-elf/bin staging directory is restored so the
# gcc driver finds as.exe/ld.exe, and tc32/bin (which holds cc1's DLLs) must be
# on PATH at build time - scripts/build.sh handles that.
#
# Usage:
#   ./scripts/install-tc32.sh                        # installs to $HOME/tc32-win-13
#   ./scripts/install-tc32.sh --prefix /d/tc32-win-13
#   ./scripts/install-tc32.sh --archive tc32_130_Windows.tar.xz
#
set -euo pipefail

TC32_URL="${TC32_URL:-https://doc.telink-semi.cn/tools/vsc/windows/toolchains/tc32_130_Windows.tar.xz}"
TC32_SHA256="${TC32_SHA256:-f1763ed4a212000dd0b585fc718a7a602bbe059638b13cc7bb0c8b4e189ee620}"
EXPECTED_GCC="4.5.1-tc32-1.3"

prefix="$HOME/tc32-win-13"
archive=""

while [ $# -gt 0 ]; do
	case "$1" in
		--prefix)  prefix="${2:?missing value}"; shift 2 ;;
		--archive) archive="${2:?missing value}"; shift 2 ;;
		-h|--help) sed -n '3,19p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
		*)         echo "install-tc32.sh: unknown argument: $1" >&2; exit 2 ;;
	esac
done

case "$(uname -s)" in
	CYGWIN*|MINGW*|MSYS*) ;;
	*) echo "install-tc32.sh: the TC32 1.3 toolchain is Windows-only; run this in Git Bash" >&2; exit 1 ;;
esac

workdir="$(mktemp -d)"
trap 'rm -rf "$workdir"' EXIT

tarball="$workdir/tc32.tar.xz"
if [ -n "$archive" ]; then
	cp "$archive" "$tarball"
else
	echo "downloading: $TC32_URL"
	curl -fsSL --retry 3 -o "$tarball" "$TC32_URL"
fi

actual="$(sha256sum "$tarball" | cut -d' ' -f1)"
[ "$actual" = "$TC32_SHA256" ] || {
	echo "install-tc32.sh: checksum mismatch (expected $TC32_SHA256, got $actual)" >&2
	exit 1
}
echo "sha256 ok: $actual"

mkdir -p "$prefix"
tar -xJf "$tarball" -C "$prefix"
[ -d "$prefix/tc32/bin" ] || { echo "install-tc32.sh: unexpected archive layout" >&2; exit 1; }

# The gcc driver resolves as/ld to .../tc32/tc32-elf/bin; recreate that directory.
mkdir -p "$prefix/tc32/tc32-elf/bin"
for tool in as ld ar nm objcopy objdump ranlib strip; do
	[ -f "$prefix/tc32/bin/tc32-elf-$tool.exe" ] &&
		cp -f "$prefix/tc32/bin/tc32-elf-$tool.exe" "$prefix/tc32/tc32-elf/bin/$tool.exe"
done

version="$("$prefix/tc32/bin/tc32-elf-gcc.exe" --version | head -1)"
echo "$version"
case "$version" in
	*"$EXPECTED_GCC"*) ;;
	*) echo "install-tc32.sh: unexpected compiler version (expected $EXPECTED_GCC)" >&2; exit 1 ;;
esac

echo
echo "installed to: $prefix"
echo "next: ./scripts/build.sh"
