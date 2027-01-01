# Getting started

Use a fresh Linux checkout. Run commands from the directory containing
`manifest/` and `tools/`. Install Git, Bash, Python 3.12 or newer with pip
and venv, CMake, Ninja, Make, GCC and G++, the devicetree compiler, pkg-config,
libpng development files, Arm GNU Toolchain and `qemu-system-arm`. The full
test suite also uses Perl and Node.js with the built-in test runner.

## Prepare the workspace

```sh
tools/setup.sh
. .venv/bin/activate
export ZEPHYR_BASE="$PWD/third_party/zephyr"
```

Setup needs network access and several gigabytes of disk space. It creates a
west workspace, fetches dependencies and controller blobs, applies patches and
installs Python and formatting tools. Repeat the activation and export in each
new shell. Keep separate dependency trees when experimenting with different
patch sets.

## Emulated Cortex-M33

Set `GNUARMEMB_TOOLCHAIN_PATH` to the installation prefix containing
`bin/arm-none-eabi-gcc`. The example defaults to a system installation.
Ensure `qemu-system-arm` is on the executable search path.

```sh
export ZEPHYR_TOOLCHAIN_VARIANT=gnuarmemb
export GNUARMEMB_TOOLCHAIN_PATH="${GNUARMEMB_TOOLCHAIN_PATH:-/usr}"
west build -b mps2/an521/cpu0/janus -d build/qemu main
ctest --test-dir build/qemu -R '^qemu_(hello|smoke)$' --output-on-failure
```

CTest sets up a separate simulated flash file for each scenario. Check
`build/qemu/qemu_hello.png` for the first frame. Run
`west build -d build/qemu -t serve` to open the QEMU bridge, then visit
[the local page](http://127.0.0.1:8081). Stop the server with Ctrl-C.
[The simulator's page](testing.md#the-simulators-page) says what it does as a watch does.

This build has no Bluetooth. For one that a simulated phone can pair with, see
[A phone for QEMU](testing.md#a-phone-for-qemu).

To exercise recovery and installation against simulated storage, build JBM
in a separate directory.

```sh
west build -b mps2/an521/cpu0/janus -d build/jbm-qemu jbm
ctest --test-dir build/jbm-qemu --output-on-failure
```

## Build for a watch

Keep the Arm environment above. These commands build the two programs for
the Plus model in separate directories. They perform no device operations.

```sh
west build -b hk10promax/sf32lb525uc6/plus -d build/watch main
west build -b hk10promax/sf32lb525uc6/plus -d build/jbm jbm
```

For the base model use `hk10promax/sf32lb525uc6`, for the HK10 ULTRA3
`hk10promax/sf32lb525uc6/ultra3`, and fresh output directories. JBM built for
one of them installs only on watches [with the same kind of
screen](../architecture/boot-manager.md#the-watches-a-jbm-serves).
See [Hardware](../hardware/hk10promax.md) and [Configuration](configuration.md).

To try a build on a watch without installing it, make it a [RAM image](ram-image.md).

## Troubleshooting

- Missing west extensions usually indicate an inactive environment or
  incomplete setup. Check the workspace and the [patch series](upstream-patches.md).
- For an unknown board, check the full board argument including its qualifier.
  Use a new output directory after changing the board or toolchain.
- `qemu_clock_rate` fails with the QEMU 8.2.2 of Ubuntu 24.04. The tests pass
  with 11.1.4, which `.github/actions/setup/qemu.sh DIRECTORY` builds.
- If CTest reports no tests, inspect `ctest --test-dir build/qemu -N` and
  confirm the application and board. An empty selection provides no coverage.
