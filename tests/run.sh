#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: tests/run.sh [--ultra3] [output directory]
#
# With --ultra3 it runs one part alone, which a run without it leaves out, so that the two can go
# side by side, each with a directory of its own: main's tests and those with the tests'
# applications, both at the size of the HK10 ULTRA3's screen (main/boards/mps2_ultra3.overlay).
#
# First checks the tree against the rules of its AGENTS.md files (tools/check/), and that checker
# with its own tests, and runs the phone's web page's tests with Node. Then runs every test under
# tests/ with Twister on QEMU's Cortex-M33 and the portable power policy on a
# Cortex-M3 as well. The runner repeats both sets of tests and
# fails unless each printed the same both times, but for the times of the log lines, which on
# QEMU may move by a tick: any other difference is a bug. Last, it builds the firmware (main/)
# and Janus Boot Manager (jbm/) for each board, and runs their ports' tests, the watch's
# included, then builds both for a development watch on the bench (dev.conf), and runs JBM's boot
# chain on QEMU, one start after another on one flash file, and the RAM image that JBM starts.
#
# Each step that fails says so as it fails, "run.sh: FAILED: <step>", and the run goes on; at
# its end they are listed again, and the exit status is 1.
#
# Run it after tools/setup.sh, with .venv active. QEMU
# builds with ZEPHYR_TOOLCHAIN_VARIANT, gnuarmemb from /usr if unset.

set -euo pipefail

tests=$(cd "$(dirname "$0")" && pwd)
ultra3=
if [[ ${1:-} == --ultra3 ]]; then
	ultra3=-ultra3
	shift
fi
out=${1:-$(west topdir)/build/tests$ultra3}
# Absolute: the builds hand it on to their tests, which run in directories of their own
mkdir -p "$out"
out=$(cd "$out" && pwd)
twister="$(west list -f {abspath} zephyr)/scripts/twister"
arm_variant=${ZEPHYR_TOOLCHAIN_VARIANT:-gnuarmemb}
export GNUARMEMB_TOOLCHAIN_PATH=${GNUARMEMB_TOOLCHAIN_PATH:-/usr}
failed=()

# A step that failed: said now, and listed again at the end
fail() {
	echo "run.sh: FAILED: $1"
	failed+=("$1")
}

# How it went, for the end
result() {
	if ((${#failed[@]} > 0)); then
		echo "run.sh: ${#failed[@]} steps failed:"
		printf 'run.sh: FAILED: %s\n' "${failed[@]}"
		exit 1
	fi
	echo "run.sh: every step passed"
}

board=mps2/an521/cpu0/janus
if [[ -n $ultra3 ]]; then
	for apps in n y; do
		dir=$out/main_apps_$apps
		rm -rf "$dir"
		if ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant west build -b "$board" -d "$dir" "$tests/../main" -- \
		   "-DEXTRA_DTC_OVERLAY_FILE=$tests/../main/boards/mps2_ultra3.overlay" \
		   -DCONFIG_JANUS_TEST_APPS=$apps; then
			ctest --test-dir "$dir" -j 8 --no-tests=error --output-on-failure ||
				fail "ctest of main at the ULTRA3's size, the tests' applications: $apps"
		else
			fail "build of main at the ULTRA3's size, the tests' applications: $apps"
		fi
	done
	result
	exit
fi

python3 -I "$tests/../tools/check/check.py" || fail "check"
python3 -I "$tests/../tools/check/test_check.py" || fail "check's own tests"
python3 -I "$tests/../tools/test_gen_font_family.py" || fail "font family generator checks"
python3 -I "$tests/../tools/test_gen_font_subset.py" || fail "RAM image font cut checks"
python3 -I "$tests/scripts/test_power_idle.py" || fail "standby capture checks"
python3 -I "$tests/scripts/test_cpu_cadence.py" || fail "launcher cadence checks"
python3 -I "$tests/scripts/test_mksys.py" || fail "page version and Repeat source checks"
python3 -I "$tests/scripts/test_epic_report.py" || fail "graphics capture checks"
python3 -I "$tests/scripts/test_pulse.py" || fail "pulse module checks"
python3 -I "$tests/scripts/test_board_root_bindings.py" || fail "board root binding checks"
python3 -I "$tests/../tools/release/test_release.py" || fail "release script checks"
python3 -I "$tests/../tools/link/vectors.py" --check || fail "vectors of the link's session"
# The phone's web page against its fake watch; without Node they cannot run, which fails too
if command -v node >/dev/null; then
	node --test "$tests"/../tools/webota/test/*.test.mjs || fail "webota's tests"
	# Skipped without what they need, which a clone does not have: said, not failed
	[[ -n ${SIFLI02_KEYS:-} ]] ||
		echo "run.sh: webota's tests of signed packages skipped: SIFLI02_KEYS not set"
	[[ -n ${STOCK_OTA_ZIP:-} ]] ||
		echo "run.sh: webota's test of the stock package skipped: STOCK_OTA_ZIP not set"
else
	fail "webota's tests: no node"
fi

# What each test printed in the last run, one file per test: <name>.log in directory $2. Each log
# line's time is left out: on QEMU it may move by a tick from one run to the next, while the
# lines' order and text may not.
save_logs() {
	local dir=$1 to=$2 log name

	mkdir -p "$to"
	while read -r log; do
		name=${log#"$dir"/}
		name=${name%/handler.log}
		sed -E 's/^\[ *[0-9]+\.[0-9]{6}\] //' "$log" > "$to/${name//\//_}.log"
	done < <(find "$dir" -name handler.log ! -path "$to/*")
}

platforms=(-p "$board" -p qemu_cortex_m3)
dir=$out/${board//\//_}
rm -rf "$dir"

if ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant "$twister" -T "$tests" "${platforms[@]}" -O "$dir" \
   -A "$tests/../boards" --inline-logs; then
	save_logs "$dir" "$dir/first"
	# Gone before the second run, so a test that does not run again cannot pass
	find "$dir" -name handler.log ! -path "$dir/first/*" -delete

	# The builds are reused as they are, so only the runs can differ
	ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant "$twister" -T "$tests" "${platforms[@]}" -O "$dir" \
		-A "$tests/../boards" --no-clean --aggressive-no-clean || fail "twister on QEMU, again"
	save_logs "$dir" "$dir/second"

	if diff -r "$dir/first" "$dir/second"; then
		echo "QEMU: every test printed the same twice"
	else
		fail "QEMU: some test printed differently the second time"
	fi
else
	fail "twister on QEMU"
fi

for app in main jbm; do
	dir=$out/${app}_${board//\//_}
	rm -rf "$dir"
	if ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant west build -b "$board" -d "$dir" "$tests/../$app"; then
		ctest --test-dir "$dir" --output-on-failure || fail "ctest of $app on $board"
	else
		fail "build of $app for $board"
	fi
done
# main with the tests' applications, for the tests of what an application does (tests/apps)
dir=$out/main_apps_${board//\//_}
rm -rf "$dir"
if ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant west build -b "$board" -d "$dir" "$tests/../main" -- \
   -DCONFIG_JANUS_TEST_APPS=y; then
	ctest --test-dir "$dir" --output-on-failure || fail "ctest of main with the tests' applications"
else
	fail "build of main with the tests' applications"
fi

# The watch's builds: JBM and JanusOS laid out in its PSRAM as they are to be, and
# failing to build when they are too large (main/boards/hk10promax.cmake,
# jbm/boards/hk10promax.cmake)
for app in main jbm; do
	dir=$out/${app}_hk10promax
	rm -rf "$dir"
	if ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant west build -b hk10promax/sf32lb525uc6 -d "$dir" \
	   "$tests/../$app"; then
		ctest --test-dir "$dir" --output-on-failure || fail "ctest of $app on hk10promax"
	else
		fail "build of $app for hk10promax"
	fi
done
# The variants of the Pro Max+ and, for JBM, the ULTRA3: their own files are their board's, found
# through the fallback in cmake/janus_app_board.cmake, and their model their variant's (main/Kconfig)
for built in main:plus jbm:plus jbm:ultra3; do
	app=${built%:*}
	variant=${built#*:}
	dir=$out/${app}_hk10promax_$variant
	rm -rf "$dir"
	if ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant west build -b "hk10promax/sf32lb525uc6/$variant" \
	   -d "$dir" "$tests/../$app"; then
		ctest --test-dir "$dir" --output-on-failure || fail "ctest of $app on hk10promax/$variant"
	else
		fail "build of $app for hk10promax/$variant"
	fi
done
# JanusOS for the ULTRA3, as a RAM image, with the shell, whose lcd command knows its panel. The
# charger is set up and the processor's supply goes with its clock, as on the Pro Max+
dir=$out/main_hk10promax_ultra3
rm -rf "$dir"
if ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant west build -b hk10promax/sf32lb525uc6/ultra3 -d "$dir" \
   "$tests/../main" -- -DEXTRA_CONF_FILE="$tests/../shell/shell.conf" -DJANUS_RAM_IMAGE=ON; then
	ctest --test-dir "$dir" --output-on-failure || fail "ctest of main on hk10promax/ultra3"
else
	fail "build of main for hk10promax/ultra3"
fi
for line in CONFIG_JANUS_MODEL=\"hk10ultra3\" CONFIG_DISPLAY_SH8603=y CONFIG_CHARGER_ETA4662=y \
	CONFIG_SF32LB52X_DVFS=y CONFIG_JANUS_CPU_GOVERNOR=y CONFIG_JANUS_SHELL=y; do
	grep -q "^$line\$" "$dir/zephyr/.config" || fail "main on hk10promax/ultra3: no $line"
done
! grep -q '^CONFIG_CHARGER_ETA4662_AS_FOUND=y$' "$dir/zephyr/.config" ||
	fail "main on hk10promax/ultra3: the charger is left as it is found"
# Each program has the panels of its own watches and no other's: nothing tells the ULTRA3's IC from
# every other one, and that watch has none of the others. And each JBM installs on the watches whose
# panel it has, and on those alone (jbm/Kconfig.watches)
for built in hk10promax hk10promax_plus hk10promax_ultra3; do
	panels='CONFIG_DISPLAY_FT2308=y CONFIG_DISPLAY_ILI8688F=y '
	serves='CONFIG_JBM_SERVES_PROMAX=y '
	if [[ $built == hk10promax_ultra3 ]]; then
		panels='CONFIG_DISPLAY_SH8603=y '
		serves='CONFIG_JBM_SERVES_ULTRA3=y '
	fi
	for app in main jbm; do
		got=$(grep -E '^CONFIG_DISPLAY_(FT2308|ILI8688F|SH8603)=y$' \
			"$out/${app}_$built/zephyr/.config" | sort | tr '\n' ' ' || true)
		[[ $got == "$panels" ]] || fail "${app}_$built: its panels are $got"
	done
	got=$(grep -E '^CONFIG_JBM_SERVES_\w+=y$' "$out/jbm_$built/zephyr/.config" | sort |
		tr '\n' ' ' || true)
	[[ $got == "$serves" ]] || fail "jbm_$built: it serves $got"
done
JANUS_BOARD_BUILD_MAIN="$out/main_${board//\//_}" \
	JANUS_BOARD_BUILD_WATCH="$out/main_hk10promax" \
	JANUS_BOARD_BUILD_PLUS="$out/main_hk10promax_plus" \
	JANUS_BOARD_BUILD_ULTRA3="$out/main_hk10promax_ultra3" \
	python3 -I "$tests/scripts/test_board_root_bindings.py" RealBoardBuilds ||
	fail "board root bindings in the builds"
# The development builds for a watch on the bench (dev.conf): JBM with the shell, and JanusOS
dir=$out/jbm_hk10promax_dev
rm -rf "$dir"
conf="$tests/../jbm/boards/hk10promax-dev.conf;$tests/../shell/shell.conf"
ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant west build -b hk10promax/sf32lb525uc6 -d "$dir" \
	"$tests/../jbm" -- -DEXTRA_CONF_FILE="$conf" || fail "build of jbm for hk10promax, dev"
dir=$out/main_hk10promax_dev
rm -rf "$dir"
ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant west build -b hk10promax/sf32lb525uc6 -d "$dir" \
	"$tests/../main" -- -DEXTRA_CONF_FILE="$tests/../main/boards/hk10promax-dev.conf" ||
	fail "build of main for hk10promax, dev"
# The same on the Pro Max+: the board's files, its own model, and its own board files found by
# the variant's build, as with the plain builds above
dir=$out/jbm_hk10promax_plus_dev
rm -rf "$dir"
ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant west build -b hk10promax/sf32lb525uc6/plus -d "$dir" \
	"$tests/../jbm" -- -DEXTRA_CONF_FILE="$conf" || fail "build of jbm for hk10promax/plus, dev"
dir=$out/main_hk10promax_plus_dev
rm -rf "$dir"
ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant west build -b hk10promax/sf32lb525uc6/plus -d "$dir" \
	"$tests/../main" -- -DEXTRA_CONF_FILE="$tests/../main/boards/hk10promax-dev.conf" ||
	fail "build of main for hk10promax/plus, dev"
grep -q '^CONFIG_JANUS_MODEL="hk10promaxplus"$' "$out/main_hk10promax_plus_dev/zephyr/.config" ||
	fail "main on hk10promax/plus: not the Pro Max+ model"
grep -q '^CONFIG_JANUS_BENCH_SUPPLY=y$' "$out/main_hk10promax_plus_dev/zephyr/.config" ||
	fail "main on hk10promax/plus, dev: no bench supply"
grep -q '^CONFIG_BT_DEVICE_NAME="JanusOS"$' "$out/main_hk10promax_plus_dev/zephyr/.config" ||
	fail "main on hk10promax/plus: its board's Bluetooth options were not found"
grep -q 'user_partition' "$out/main_hk10promax_plus_dev/zephyr/zephyr.dts" ||
	fail "main on hk10promax/plus: its board's overlay was not found"
grep -q '^CONFIG_JANUS_BENCH_SUPPLY=y$' "$out/jbm_hk10promax_plus_dev/zephyr/.config" ||
	fail "jbm on hk10promax/plus, dev: no bench supply"
grep -q '^CONFIG_BT_DEVICE_NAME="Janus Boot Manager"$' \
	"$out/jbm_hk10promax_plus_dev/zephyr/.config" ||
	fail "jbm on hk10promax/plus: its board's Bluetooth options were not found"
for dir in jbm_hk10promax_dev jbm_hk10promax_plus_dev; do
	! grep -q '^CONFIG_INPUT_FT3168=y$' "$out/$dir/zephyr/.config" ||
		fail "$dir: touch driver is enabled"
	! grep -q '^CONFIG_JANUS_SCREEN_TOUCH=y$' "$out/$dir/zephyr/.config" ||
		fail "$dir: screen touch is enabled"
done
for dir in jbm_hk10promax jbm_hk10promax_plus jbm_hk10promax_ultra3; do
	grep -q '^CONFIG_INPUT_FT3168=y$' "$out/$dir/zephyr/.config" ||
		fail "$dir: touch driver is not enabled"
done
for dir in main_hk10promax main_hk10promax_dev main_hk10promax_plus main_hk10promax_plus_dev; do
	grep -q '^CONFIG_INPUT_FT3168=y$' "$out/$dir/zephyr/.config" ||
		fail "$dir: touch driver is not enabled"
done

# Verify the instrumented memory handoff without enabling diagnostics in
# either the production configuration or the standard development build.
dir=$out/main_retention_checks
rm -rf "$dir"
if ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant west build -b hk10promax/sf32lb525uc6/plus -d "$dir" \
   "$tests/../main" -- -DCONFIG_SF32LB52X_PM_VERIFY_IMAGE=y -DCONFIG_SF32LB52X_PM_STAMP=y \
   -DCONFIG_JANUS_POWER_STATS=y; then
	ctest --test-dir "$dir" -R '^janus_sleep_layout$' --no-tests=error --output-on-failure ||
		fail "memory checks in retained idle"
else
	fail "build with memory checks"
fi

# CPUFreq remains useful on a board with timer idle alone.
dir=$out/main_timer_idle
rm -rf "$dir"
if ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant west build -b hk10promax/sf32lb525uc6/plus -d "$dir" \
   "$tests/../main" -- -DCONFIG_SF32LB52X_DEEP_SLEEP=n -DCONFIG_JANUS_IDLE_POLICY=n \
   -DCONFIG_JANUS_WEBLINK_RETAINED_CONN=n -DCONFIG_JANUS_POWER_STATS=y; then
	ctest --test-dir "$dir" -R '^janus_idle_clocks$' --no-tests=error --output-on-failure ||
		fail "CPUFreq without retention"
else
	fail "build without retention"
fi

# A bench supply still requires sufficient charge. A JBM built without the RAM load, which every
# other one here has, refuses such a package. And one that serves one kind of watch only, as the
# watches' own do (jbm/Kconfig.watches), takes the other kind for watches it does not know.
unserved='jbm_q_((charger_|off_)?unserved_kept|restore_.*)'
for mode in bench no_ram only_promax only_ultra3; do
	dir=$out/jbm_${mode}_${board//\//_}
	rm -rf "$dir"
	option=CONFIG_JANUS_BENCH_SUPPLY=y
	test_name=jbm_q_bench
	case $mode in
	no_ram)
		option=CONFIG_JBM_RAM_LOAD=n
		test_name=jbm_q_ram_refused_kept
		;;
	only_promax)
		option=CONFIG_JBM_SERVES_ULTRA3=n
		test_name=$unserved
		;;
	only_ultra3)
		option=CONFIG_JBM_SERVES_PROMAX=n
		test_name=$unserved
		;;
	esac
	if ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant west build -b "$board" -d "$dir" "$tests/../jbm" -- \
	   "-D$option"; then
		ctest --test-dir "$dir" -R "^$test_name$" --no-tests=error --output-on-failure ||
			fail "ctest of jbm, $mode"
	else
		fail "build of jbm for $board, $mode"
	fi
done

# JBM's boot chain (jbm/tests/boot_chain.py): a JBM as a watch taken over has it, and the same one
# hanging before it is up, and ending as soon as its start is counted, for the tests of the way back
# from it, and one for another kind of watch
chain=("-DEXTRA_CONF_FILE=$tests/../jbm/boards/mps2_chain.conf"
       "-DEXTRA_DTC_OVERLAY_FILE=$tests/../jbm/boards/mps2_chain.overlay")
stall=$out/jbm_chain_stall_${board//\//_}
fault=$out/jbm_chain_fault_${board//\//_}
spin=$out/jbm_chain_spin_${board//\//_}
unserving=$out/jbm_chain_unserving_${board//\//_}
dir=$out/jbm_chain_${board//\//_}
rm -rf "$stall" "$fault" "$spin" "$unserving" "$dir"
if ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant west build -b "$board" -d "$stall" "$tests/../jbm" -- \
   "${chain[@]}" -DCONFIG_JBM_TEST_STALL=y &&
   ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant west build -b "$board" -d "$fault" "$tests/../jbm" -- \
   "${chain[@]}" -DCONFIG_JBM_TEST_EARLY_FAULT=y &&
   ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant west build -b "$board" -d "$spin" "$tests/../jbm" -- \
   "${chain[@]}" -DCONFIG_JBM_TEST_EARLY_SPIN=y &&
   ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant west build -b "$board" -d "$unserving" "$tests/../jbm" -- \
   "${chain[@]}" -DCONFIG_JBM_SERVES_PROMAX=n &&
   ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant west build -b "$board" -d "$dir" "$tests/../jbm" -- \
   "${chain[@]}" "-DJBM_CHAIN_STALL_BUILD=$stall" "-DJBM_CHAIN_FAULT_BUILD=$fault" \
   "-DJBM_CHAIN_SPIN_BUILD=$spin" "-DJBM_CHAIN_UNSERVING_BUILD=$unserving"; then
	ctest --test-dir "$dir" -R '^jbm_chain_' -j 8 --no-tests=error --output-on-failure ||
		fail "ctest of jbm's boot chain"
else
	fail "build of jbm's boot chain"
fi
# The image that runs from RAM (docs/development/ram-image.md), started by that JBM
jbm=$dir
dir=$out/main_ram_${board//\//_}
rm -rf "$dir"
if ZEPHYR_TOOLCHAIN_VARIANT=$arm_variant west build -b "$board" -d "$dir" "$tests/../main" -- \
   -DJANUS_RAM_IMAGE=ON "-DJANUS_RAM_IMAGE_JBM_BUILD=$jbm" \
   "-DEXTRA_DTC_OVERLAY_FILE=$tests/../jbm/boards/mps2_chain.overlay"; then
	ctest --test-dir "$dir" -R ram_image --no-tests=error --output-on-failure ||
		fail "ctest of the RAM image"
else
	fail "build of the RAM image"
fi

echo "run.sh: left out: the tests at the size of the ULTRA3's screen (--ultra3)"
result
