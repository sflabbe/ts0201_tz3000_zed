#!/usr/bin/env bash
#
# run.sh - F01 host regression suite.
#
# Builds and runs every host test with the system C compiler. No TC32
# toolchain, no Zigbee stack, no hardware.
#
#   ./tests/run.sh                 all suites
#   ./tests/run.sh reporting       one suite (reporting|acquisition|battery|sensor)
#   CC=clang ./tests/run.sh        another compiler
#
# Exit status: 0 all expected results, 1 a failure or an unexpected pass,
# 2 the suite could not be built or no compiler was found.
#
set -u

tests="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$tests/.." && pwd)"
build="out/tests"

case "$(uname -s)" in
	MINGW*|MSYS*|CYGWIN*) native() { cygpath -m "$1"; } ;;
	*)                    native() { printf '%s\n' "$1"; } ;;
esac

cc="${CC:-}"
if [ -z "$cc" ]; then
	for candidate in gcc cc clang; do
		if command -v "$candidate" >/dev/null 2>&1; then
			cc="$candidate"
			break
		fi
	done
fi
if [ -z "$cc" ]; then
	echo "run.sh: no host C compiler found (set CC)" >&2
	exit 2
fi

cd "$repo" || exit 2
mkdir -p "$build" || exit 2

# The production sources are compiled unmodified, so keep the warnings that
# matter and silence the ones they legitimately produce.
common="-std=c99 -O1 -Wall -Wextra -Wno-unused-parameter -Wno-unused-variable"
common="$common -Wno-unused-function -Wno-sign-compare -Wno-unused-but-set-variable"
# src/app_on_off.c holds 32-bit task arguments in u32 through the SDK timers.
common="$common -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast"

zcl_reporting="$(native "$repo/src/zigbee/zcl/zcl_reporting.c")"

suite_reporting() {
	"$cc" $common -Itests/mock -Itests/lib \
		"-DZCL_REPORTING_C=\"$zcl_reporting\"" \
		tests/reporting/reporting_test.c tests/lib/result.c \
		-o "$build/reporting" || return 2
	"$build/reporting"
}

suite_acquisition() {
	"$cc" $common -Itests/mock -Itests/lib -Isrc/include -Isrc/sensors \
		tests/acquisition/acquisition_test.c tests/mock/stub.c \
		src/app_sensor.c src/sensors/cht8305.c src/zigbee/zcl/zcl_reporting.c \
		tests/lib/result.c -o "$build/acquisition" || return 2
	"$build/acquisition"
}

suite_battery() {
	"$cc" $common -Itests/battery/mock -Itests/lib -Isrc/include \
		tests/battery/battery_test.c tests/lib/result.c \
		-o "$build/battery" || return 2
	"$build/battery"
}

suite_sensor() {
	"$cc" $common -Itests/mock -Itests/lib -Isrc/include -Isrc/sensors \
		tests/sensor/sensor_test.c tests/mock/stub.c \
		src/app_sensor.c src/sensors/cht8305.c src/zigbee/zcl/zcl_reporting.c \
		src/app_on_off.c tests/lib/result.c -o "$build/sensor" || return 2
	"$build/sensor"
}

# The 24 h profile is a measurement, not a gate: the same driver is built twice,
# once against the frozen pre-F04.1 baseline and once against production code, so
# the two profiles can be compared on identical input.
suite_profile() {
	profile_src="$(native "$repo/tests/profile/profile_test.c")"
	baseline="$(native "$repo/tests/profile/baseline/zcl_reporting_pre_f041.c")"

	"$cc" $common -Itests/mock \
		"-DZCL_REPORTING_C=\"$baseline\"" \
		"$profile_src" -o "$build/profile_baseline" || return 2
	"$cc" $common -Itests/mock \
		"-DZCL_REPORTING_C=\"$zcl_reporting\"" \
		"$profile_src" -o "$build/profile" || return 2

	"$build/profile_baseline" "F04.0 baseline (before)" || return 2
	"$build/profile" "production (F04.1 / F04.2)" || return 2
	return 0
}

echo "compiler: $cc ($("$cc" --version 2>&1 | head -1))"

selected="${1:-all}"
case "$selected" in
	all|reporting|acquisition|battery|sensor|profile) ;;
	*)
		echo "run.sh: unknown suite '$selected' (all|reporting|acquisition|battery|sensor|profile)" >&2
		exit 2
		;;
esac

failed=""
not_built=""

for name in reporting acquisition battery sensor profile; do
	if [ "$selected" != "all" ] && [ "$selected" != "$name" ]; then
		continue
	fi

	echo
	echo "===== $name ====="
	"suite_$name"
	case $? in
	0)	;;
	2)	not_built="$not_built $name" ;;
	*)	failed="$failed $name" ;;
	esac
done

echo
if [ -n "$not_built" ]; then
	echo "suite build failed:$not_built" >&2
	exit 2
fi
if [ -n "$failed" ]; then
	echo "suite failed:$failed" >&2
	exit 1
fi

if [ "$selected" = "all" ]; then
	echo "all host regression suites show the expected results"
else
	echo "$selected: expected results"
fi
