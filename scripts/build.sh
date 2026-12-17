#!/usr/bin/env bash
#
# build.sh - build board 0x15 with the original Telink TC32 1.3 toolchain.
#
#   ./scripts/build.sh             build into out/artifacts/
#   ./scripts/build.sh --baseline  build, then compare against the published hashes
#   ./scripts/build.sh --verify    verify the published artifacts in bin/ (no build)
#
# Generated artifacts are written to out/artifacts via the makefile's BIN_PATH;
# bin/ stays read-only reference data. Toolchain: $TC32_ROOT (default
# $HOME/tc32-win-13), installed by ./scripts/install-tc32.sh.
#
set -euo pipefail

repo="$(cd "$(dirname "$0")/.." && pwd)"
project="ts0201_tz3000_0x15_zed"
board_def="BOARD_HXDZ_ZBWSD_V02"
tc32="${TC32_ROOT:-$HOME/tc32-win-13}"
artifacts="out/artifacts"

# BUILD_DATE of the published v1.0.10 binaries. The upstream derivation is broken
# (docs/BASELINE.md), so it is passed explicitly on the make command line.
release_date="'2','0','2','6','0','7','1','1'"

sha1_bin="a1740b3d6c1a0a172833a5aa77768adaa4a94072"
sha256_bin="34ab2ee190e99ca35b35a181934f5c7dd74ca5713c891dc0009ba28bb254c7e5"
sha256_ota_native="02b677236f5d6bd4c28a54d7e067fde65d8a8ef2fe9a5844f0538ea85d0d12ad"
sha256_ota_tuya="4aacc36950468cb8ce7cce8b1b63428b53d05641fe141b0067678b4ec3baae0a"

fail=0
runner=""
trap 'rm -f "${runner:-}"' EXIT

check() { # path expected label
	local got
	if [ ! -f "$repo/$1" ]; then
		printf '  %-22s MISSING (%s)\n' "$3" "$1"
		fail=1
		return
	fi
	got="$(sha256sum "$repo/$1" | cut -d' ' -f1)"
	if [ "$got" = "$2" ]; then
		printf '  %-22s OK\n' "$3"
	else
		printf '  %-22s MISMATCH\n    expected %s\n    got      %s\n' "$3" "$2" "$got"
		fail=1
	fi
}

compare() { # directory label
	fail=0
	echo "comparing $2 against the published baseline:"
	check "$1/${project}_last_version.bin" "$sha256_bin" "firmware"
	check "$1/6565-0215-10103001-${project}.zigbee" "$sha256_ota_native" "OTA native update"
	check "$1/1141-d3a3-1111114b-${project}.zigbee" "$sha256_ota_tuya" "OTA Tuya migration"

	local got
	got="$(sha1sum "$repo/$1/${project}_last_version.bin" 2>/dev/null | cut -d' ' -f1)"
	if [ "$got" = "$sha1_bin" ]; then
		printf '  %-22s OK\n' "firmware SHA-1"
	else
		printf '  %-22s MISMATCH (got %s)\n' "firmware SHA-1" "${got:-missing}"
		fail=1
	fi

	[ "$fail" -eq 0 ] && echo "result: PASS" || echo "result: FAIL"
	return "$fail"
}

build() {
	[ -x "$tc32/tc32/bin/tc32-elf-gcc.exe" ] || {
		echo "build.sh: no toolchain at $tc32 (run ./scripts/install-tc32.sh)" >&2
		exit 2
	}

	# The makefile runs tl_check_fw.py / zigbee_ota.py; the toolchain bundle has
	# no Python, so expose the host interpreter as python3 in the MSYS environment.
	if [ ! -x "$tc32/shim/python3" ]; then
		local py
		py="$(command -v python || command -v python3 || true)"
		[ -n "$py" ] || { echo "build.sh: python not found on PATH" >&2; exit 2; }
		mkdir -p "$tc32/shim"
		printf '#!/bin/sh\nexec "%s" "$@"\n' "$(cygpath -w "$py")" > "$tc32/shim/python3"
		chmod +x "$tc32/shim/python3"
	fi

	mkdir -p "$repo/$artifacts"
	rm -f "$repo/$artifacts"/*.bin "$repo/$artifacts"/*.zigbee

	# Drive the unmodified upstream makefile with the MSYS make from the toolchain.
	runner="$(mktemp)"
	cat > "$runner" <<EOF
export PATH=/shim:/bin:/tc32/bin
cd "$(cygpath -m "$repo")" || exit 1
tc32-elf-gcc --version | head -1
make clean >/dev/null 2>&1
make PROJECT_NAME="$project" \\
     PROJECT_DEF="-DBOARD=$board_def" \\
     DEBUG="-DUART_PRINTF_MODE=OFF" \\
     BIN_PATH="$artifacts" \\
     COMPILE_PREFIX="$(cygpath -m "$tc32")/tc32/bin/tc32" \\
     ZCL_VERSION_FILE="$release_date"
EOF
	"$tc32/bin/bash.exe" "$(cygpath -w "$runner")"
	echo
	echo "artifacts in $artifacts/:"
	ls -l "$repo/$artifacts"
}

case "${1:-}" in
	--verify)
		compare "bin" "the published reference artifacts"
		exit $?
		;;
	--baseline)
		build
		echo
		compare "$artifacts" "the generated artifacts"
		exit $?
		;;
	"")
		build
		;;
	*)
		echo "build.sh: unknown argument: $1" >&2
		exit 2
		;;
esac
