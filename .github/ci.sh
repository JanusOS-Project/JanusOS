#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: .github/ci.sh style
#        .github/ci.sh host
#        .github/ci.sh qemu main|main-apps|main-trace|main-replay|main-record|main-pulse|
#                           main-ram|main-ultra3|jbm|jbm-debug|jbm-chain [PART/PARTS]
#        .github/ci.sh phone web|link|unowned|whole|ram
#        .github/ci.sh e2e [quick|long [PART/PARTS]]
#        .github/ci.sh twister PART/PARTS
#        .github/ci.sh watch MODEL
#
# What each job of the workflows runs (.github/workflows/ci.yml), and nothing of GitHub's: the
# same on a machine of one's own, in the activated workspace, from the repository's root.
# tests/run.sh is the whole suite in one run, with what is left out here
# (docs/development/testing.md, "In continuous integration").
#
# Builds go to build/ci/, a release's firmware to out/release/. JOBS is how many things are done
# at once, as many as there are processors by default.

set -euo pipefail

# On a machine that others use too
[[ -z ${ACT:-} ]] || renice -n 10 $$ > /dev/null

cd "$(dirname "$0")/.."
root=$PWD
jobs=${JOBS:-$(nproc)}
# Of the builds that are not started here, but by a CTest
export CMAKE_BUILD_PARALLEL_LEVEL=$jobs
board=mps2/an521/cpu0/janus
failed=0

# A check that failed: the others are run all the same, and the job fails at its end
check() {
	echo "== $*"
	"$@" || { echo "ci.sh: FAILED: $*"; failed=1; }
}

# A warning in the log of a build for QEMU, but for those build.py lets through, and what is of
# this board alone: its random numbers, which are none, the flash file's partitions, and how
# newer releases of CMake than the pinned dependencies know see the bridge's build
warnings() {
	python3 -I - "$1" <<'PY'
import sys
sys.path.insert(0, 'tools/release')
import build
known = build.KNOWN + ('TEST_RANDOM_GENERATOR', 'CONFIG_TEST_CSPRNG_GENERATOR',
                       '(ranges_format): /nand-flash/', 'avoid_default_addr_size',
                       'Policy CMP0225 is not set')
found = build.warnings(open(sys.argv[1], encoding='utf-8', errors='replace').read(), known)
print('\n'.join(found))
sys.exit(1 if found else 0)
PY
}

# build DIRECTORY APPLICATION [CMake arguments]: for QEMU
build() {
	local dir=build/ci/$1 app=$2
	shift 2
	rm -rf "$dir"
	mkdir -p "$dir"
	west build -o=-j"$jobs" -b "$board" -d "$dir" "$app" -- "$@" 2>&1 | tee "$dir.log"
	warnings "$dir.log"
}

tests() {
	ctest --test-dir "build/ci/$1" -j "$jobs" --output-on-failure "${@:2}"
}

# Ends it all if what is given is not a part of several
is_part() {
	if [[ ! $1 =~ ^([1-9][0-9]?)/([1-9][0-9]?)$ ]] || ((BASH_REMATCH[1] > BASH_REMATCH[2])); then
		echo "ci.sh: '$1' is no PART/PARTS, as 1/3 to 3/3 are"
		exit 2
	fi
}

# tests_part DIRECTORY PART PARTS PATTERN: of the CTests whose names fit, every PARTSth from the
# PARTth on, so that each is in one part, a new one too. A test that sets something up for others
# is in one as well, and ctest runs it once more in each part that has one of those
tests_part() {
	local count
	count=$(ctest --test-dir "build/ci/$1" -N -R "$4" -FA . | sed -n 's/^Total Tests: //p')
	# Told to begin past the last one, ctest runs them all
	if (($2 > count)); then
		echo "ci.sh: part $2 of $3 is empty: $1 has $count tests"
		exit 1
	fi
	tests "$1" -R "$4" -I "$2,,$3" --no-tests=error
}

style() {
	check python3 -I tools/check/check.py
	check python3 -I tools/check/test_check.py
}

host() {
	check python3 -I tools/test_gen_font_family.py
	check python3 -I tools/test_gen_font_subset.py
	check python3 -I tests/scripts/test_power_idle.py
	check python3 -I tests/scripts/test_cpu_cadence.py
	check python3 -I tests/scripts/test_mksys.py
	check python3 -I tests/scripts/test_epic_report.py
	check python3 -I tests/scripts/test_pulse.py
	check python3 -I tests/scripts/test_board_root_bindings.py
	check python3 -I tools/release/test_release.py
	check python3 -I tools/link/vectors.py --check
	check node --test tools/webota/test/*.test.mjs
}

qemu() {
	local name=$1 part=${2-1/1} chain one screen
	if [[ $# -gt 1 && $name != jbm-chain ]]; then
		echo "ci.sh: $name has no parts"
		exit 2
	fi
	is_part "$part"
	case $name in
	main) build main main ;;
	# With the tests' applications in place of the firmware's, for the tests of applications
	main-apps) build main-apps main -DCONFIG_JANUS_TEST_APPS=y ;;
	main-trace) build main-trace main -DEXTRA_CONF_FILE="$root/main/usage.conf" ;;
	main-replay)
		# Its own test alone: the others are main's
		build main-replay main -DEXTRA_CONF_FILE="$root/main/replay.conf" \
			-DEXTRA_DTC_OVERLAY_FILE="$root/main/replay.overlay"
		tests main-replay -R '^qemu_replay$' --no-tests=error
		return ;;
	main-record)
		# As on a watch, but for the sensor, which QEMU does not have
		build main-record main \
			-DEXTRA_CONF_FILE="$root/main/replay.conf;$root/main/record.conf" \
			-DEXTRA_DTC_OVERLAY_FILE="$root/main/replay.overlay;$root/main/record.overlay" \
			-DJANUS_RAM_IMAGE=ON -DCONFIG_JANUS_RECORD_DAY=y
		tests main-record -R '^qemu_record$' --no-tests=error
		return ;;
	main-pulse)
		build main-pulse main \
			-DEXTRA_CONF_FILE="$root/main/replay.conf;$root/main/pulse_record.conf" \
			-DEXTRA_DTC_OVERLAY_FILE="$root/main/replay.overlay" -DJANUS_RAM_IMAGE=ON
		tests main-pulse -R '^qemu_pulse$' --no-tests=error
		return ;;
	main-ram)
		# The image that runs from RAM, started by a JBM, both with what a watch keeps over a reset.
		# Its own tests: the others are main's
		chain=("-DEXTRA_DTC_OVERLAY_FILE=$root/jbm/boards/mps2_chain.overlay")
		build jbm-ram jbm "-DEXTRA_CONF_FILE=$root/jbm/boards/mps2_chain.conf" "${chain[@]}"
		build main-ram main -DJANUS_RAM_IMAGE=ON "${chain[@]}" \
			-DJANUS_RAM_IMAGE_JBM_BUILD="$root/build/ci/jbm-ram"
		tests main-ram -R 'ram_image' --no-tests=error
		return ;;
	main-ultra3)
		# As main and main-apps, at the size of the HK10 ULTRA3's screen, which takes only areas
		# on 4 pixels
		screen="-DEXTRA_DTC_OVERLAY_FILE=$root/main/boards/mps2_ultra3.overlay"
		build main-ultra3 main "$screen"
		build main-ultra3-apps main "$screen" -DCONFIG_JANUS_TEST_APPS=y
		check tests main-ultra3 --no-tests=error
		check tests main-ultra3-apps --no-tests=error
		return ;;
	jbm)
		build jbm jbm
		# And as the watches' own are, each for the watches with one kind of screen: what they do
		# on one with the other
		build jbm-only-promax jbm -DCONFIG_JBM_SERVES_ULTRA3=n
		build jbm-only-ultra3 jbm -DCONFIG_JBM_SERVES_PROMAX=n
		for one in jbm-only-promax jbm-only-ultra3; do
			check tests "$one" -R '^jbm_q_((charger_|off_)?unserved_kept|restore_.*)$' \
				--no-tests=error
		done ;;
	jbm-debug) build jbm-debug jbm -DEXTRA_CONF_FILE="$root/jbm/debug.conf" ;;
	jbm-chain)
		# A JBM as a watch taken over has it, one that hangs before it is up, those that end
		# as soon as their start is counted, and one for a watch with another screen
		chain=("-DEXTRA_CONF_FILE=$root/jbm/boards/mps2_chain.conf"
		       "-DEXTRA_DTC_OVERLAY_FILE=$root/jbm/boards/mps2_chain.overlay")
		build jbm-stall jbm "${chain[@]}" -DCONFIG_JBM_TEST_STALL=y
		build jbm-fault jbm "${chain[@]}" -DCONFIG_JBM_TEST_EARLY_FAULT=y
		build jbm-spin jbm "${chain[@]}" -DCONFIG_JBM_TEST_EARLY_SPIN=y
		build jbm-unserving jbm "${chain[@]}" -DCONFIG_JBM_SERVES_PROMAX=n
		build jbm-chain jbm "${chain[@]}" -DJBM_CHAIN_STALL_BUILD="$root/build/ci/jbm-stall" \
			-DJBM_CHAIN_FAULT_BUILD="$root/build/ci/jbm-fault" \
			-DJBM_CHAIN_SPIN_BUILD="$root/build/ci/jbm-spin" \
			-DJBM_CHAIN_UNSERVING_BUILD="$root/build/ci/jbm-unserving"
		tests_part jbm-chain "${part%/*}" "${part#*/}" '^jbm_chain_'
		return ;;
	*) echo "ci.sh: no $name"; exit 2 ;;
	esac
	tests "$name" --no-tests=error
	# What verify.py needs of a build to install and start it (tools/release/install.py)
	mkdir -p build/ci/handover
	case $name in
	main) tar -C build/ci -cf build/ci/handover/main.tar main/bridge/janus_bridge \
		main/zephyr/zephyr.elf main/zephyr/zephyr.bin main/sys.img ;;
	jbm) tar -C build/ci -cf build/ci/handover/jbm.tar jbm/bridge/janus_bridge \
		jbm/zephyr/zephyr.elf jbm/ftab_sim.bin jbm/ftab_sim_backup.bin ;;
	esac
}

# JanusOS with a radio and a phone beside it (docs/development/testing.md, "A phone for QEMU")
phone() {
	local name=$1 conf="$root/main/boards/mps2_radio.conf"
	local companion="$conf;$root/main/companion.conf" more=() support="$root/tests/support"
	local overlay="$root/main/boards/mps2_radio.overlay"
	case $name in
	web)
		# And a JBM that takes the watch over and updates itself, for the page to be told which,
		# and one with a radio that lets one client in by itself
		conf="$conf;$support/link_test.conf" overlay="$overlay;$support/log_ram.overlay"
		more=(-DJANUS_CHAIN_JBM_BUILD="$root/build/ci/phone-chain"
		      -DJANUS_PEER_JBM_BUILD="$root/build/ci/phone-peer") ;;
	link)
		conf="$companion;$support/companion_echo.conf;$support/link_test.conf"
		overlay="$overlay;$support/log_ram.overlay" ;;
	unowned) conf=$companion more=(-DCONFIG_JANUS_COMPANION_HOST=n) ;;
	whole)
		conf=$companion more=(-DCONFIG_JANUS_LOGRAM=y)
		overlay="$overlay;$support/log_ram.overlay" ;;
	ram)
		# The image that runs from RAM and the JBM that loads it (docs/development/ram-image.md)
		conf="$companion;$root/tests/e2e/janus.conf"
		overlay="$root/jbm/boards/mps2_chain.overlay;$root/tests/e2e/radio.overlay"
		more=(-DJANUS_RAM_IMAGE=ON -DJANUS_RAM_IMAGE_JBM_BUILD="$root/build/ci/phone-jbm") ;;
	*) echo "ci.sh: no $name"; exit 2 ;;
	esac
	# Without it the tests are skipped, and that is no failure to ctest
	"${JANUS_BUMBLE_PYTHON:?is not set: the Python that has Bumble}" -c 'import bumble, google.protobuf'
	[ "$name" != ram ] || build phone-jbm jbm "-DEXTRA_DTC_OVERLAY_FILE=$overlay" \
		"-DEXTRA_CONF_FILE=$root/jbm/boards/mps2_chain.conf;$root/jbm/boards/mps2_radio.conf;$root/tests/e2e/jbm.conf"
	[ "$name" != web ] || build phone-chain jbm \
		"-DEXTRA_CONF_FILE=$root/jbm/boards/mps2_chain.conf" \
		"-DEXTRA_DTC_OVERLAY_FILE=$root/jbm/boards/mps2_chain.overlay"
	[ "$name" != web ] || build phone-peer jbm \
		"-DEXTRA_CONF_FILE=$root/jbm/boards/mps2_chain.conf;$root/jbm/boards/mps2_radio.conf;$support/link_peer.conf" \
		"-DEXTRA_DTC_OVERLAY_FILE=$root/jbm/boards/mps2_chain.overlay;$root/tests/e2e/radio.overlay"
	build "phone-$name" main "-DEXTRA_CONF_FILE=$conf" "${more[@]}" \
		"-DEXTRA_DTC_OVERLAY_FILE=$overlay"
	# Most of the time they wait, each for its own
	tests "phone-$name" -L companion -j 8 --no-tests=error
}

# The web page's library against JBM and JanusOS, start after start (docs/development/testing.md,
# "The life of a watch"): .github/workflows/e2e.yml
e2e() {
	local name kind app conf dts options pid builds=() cases=${1:-quick} part=${2-1/1}
	local overlay="$root/jbm/boards/mps2_chain.overlay;$root/tests/e2e/radio.overlay"
	local jbm="$root/jbm/boards/mps2_chain.conf;$root/jbm/boards/mps2_radio.conf;$root/tests/e2e/jbm.conf"
	local janus="$root/main/boards/mps2_radio.conf;$root/main/companion.conf;$root/tests/e2e/janus.conf"
	local -A more=([jbm]="" [janus]=""
		[jbm-next]='-DCONFIG_JBM_VERSION="0.9.0"'
		[jbm-hang]='-DCONFIG_JBM_VERSION="0.9.1" -DCONFIG_JBM_TEST_STALL=y'
		[janus-next]='-DCONFIG_JANUS_VERSION="0.9.0"'
		[janus-crash]='-DCONFIG_JANUS_VERSION="0.9.1" -DCONFIG_JANUS_TEST_FAULT_MS=3000'
		[janus-hang]='-DCONFIG_JANUS_VERSION="0.9.2" -DCONFIG_JANUS_TEST_FAULT_MS=3000 -DCONFIG_JANUS_TEST_FAULT_HANG=y')
	# Before minutes of builds
	if [[ $cases != quick && $cases != long ]]; then
		echo "ci.sh: '$cases' is not quick or long; flows.py runs a single case"
		exit 2
	fi
	is_part "$part"
	"${JANUS_BUMBLE_PYTHON:?is not set: the Python that has Bumble}" -c 'import bumble'
	: "${JANUS_WEBOTA:?is not set: a checkout of janus-webota}" "${SIFLI02_KEYS:?is not set}"
	# The HK10 Pro Max's, and those of the ULTRA3, whose JBM and JanusOS are others
	for name in jbm jbm-next jbm-hang janus janus-next janus-crash janus-hang \
		ultra3-jbm ultra3-jbm-next ultra3-janus ultra3-janus-next; do
		# What only the long set has a case for
		[[ $cases != quick || $name != *-hang && $name != ultra3-*-next ]] || continue
		kind=${name#ultra3-}
		options=${more[$kind]} dts=$overlay
		case $name in
		jbm*) app=jbm conf=$jbm options+=" -DCONFIG_JBM_SERVES_ULTRA3=n" ;;
		ultra3-jbm*) app=jbm conf=$jbm options+=" -DCONFIG_JBM_SERVES_PROMAX=n" ;;
		janus*) app=main conf=$janus ;;
		# At the size of its screen, as main-ultra3
		ultra3-janus*) app=main conf=$janus options+=' -DCONFIG_JANUS_MODEL="hk10ultra3"'
			dts+=";$root/main/boards/mps2_ultra3.overlay" ;;
		esac
		# Three at a time: none needs another, and much of each is one processor's work
		if ((${#builds[@]} == 3)); then
			wait "${builds[0]}"
			builds=("${builds[@]:1}")
		fi
		# shellcheck disable=SC2086 # no value in them has a space
		(jobs=$((jobs > 3 ? jobs / 3 : 1)); build "e2e-$name" $app "-DEXTRA_CONF_FILE=$conf" \
			"-DEXTRA_DTC_OVERLAY_FILE=$dts" $options) &
		builds+=($!)
	done
	for pid in "${builds[@]}"; do wait "$pid"; done
	"$JANUS_BUMBLE_PYTHON" tests/e2e/flows.py --builds build/ci --webota "$JANUS_WEBOTA" \
		--out build/ci/e2e --part "$part" -j "$(((jobs + 1) / 2))" "$cases"
}

twister() {
	local twister
	twister="$(west list -f '{abspath}' zephyr)/scripts/twister"
	# Ubuntu's Ninja does not know Twister's job server, and each build would take the machine
	CMAKE_BUILD_PARALLEL_LEVEL=2 "$twister" -T tests -p "$board" -p qemu_cortex_m3 \
		--subset "$1" -j "$jobs" -O build/ci/twister -A "$root/boards" --inline-logs
}

watch() {
	python3 -I tools/release/build.py --model "$1" --jobs "$jobs" --ctest
}

case ${1:-} in
style | host | qemu | phone | e2e | twister | watch) "$@" ;;
*) sed -n 's/^# \(Usage: \|       \)//p' "$0" | head -8; exit 2 ;;
esac
exit "$failed"
