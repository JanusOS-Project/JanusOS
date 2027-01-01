# Build system

There are three separate inputs to a build. The [west manifest](../../manifest/west.yml)
selects dependencies. [Module metadata](../../zephyr/module.yml) exposes
JanusOS to Zephyr. An application such as [main](../../main/CMakeLists.txt)
or [JBM](../../jbm/CMakeLists.txt) supplies an entry point, configuration,
overlays and application-specific tests.

## Where to change a build

| Change | Start here |
| --- | --- |
| Add shared sources or dependencies | Layer CMake file and [layer helper](../../cmake/janus_layer.cmake) |
| Compile app code with separate identity and storage | [Application libraries](../../apps/CMakeLists.txt) |
| Check the LVGL module and application hooks | [Renderer integration](../../cmake/renderer.cmake) |
| Add system resources | [Asset build](../../assets/CMakeLists.txt) and [image builder](../../tools/mksys.py) |
| Adjust a simulator or bridge | [Ports](../../ports/) and the matching application CMake rules |
| Change upstream code | [Patch guide](upstream-patches.md) |
| Change how a build gets its version | [Version script](../../cmake/janus_version.cmake), described in [Releases](release.md#the-version) |
| Change what a release has | [Table of the firmware](../../tools/release/variants.json) |

[The west manifest](../../manifest/west.yml) imports LVGL at Zephyr's
revision under `third_party/modules/lib/gui/lvgl`. Use `west list lvgl`
to see the resolved commit. Run setup again and configure a fresh build
directory after upgrading. There is no separate JanusOS renderer clone.

Both firmware targets select `CONFIG_LVGL` and `CONFIG_LV_Z_LIBRARY_ONLY`.
The latter is an opt-in [Zephyr patch](../../zephyr/patches.yml). Turning
off automatic initialization alone still injects the Zephyr configuration
header and changes allocator selection. Library-only mode keeps Zephyr's
module, source selection and Kconfig. JanusOS supplies display, input,
time and one GUI loop. Other Zephyr applications retain the default adapters.

Use `CONFIG_LV_MEM_SIZE` in bytes. The built-in allocator obtains its pool
through OSAL at startup. The `janus_lvgl` interface target exports headers to
portable consumers. It has no sources. Zephyr links the library once.
[Renderer hooks](../../cmake/renderer.cmake) apply the OSAL pool provider to
the module, the test assertion handler only for test images and the RGB565
extension only to the matching software renderer file.

[Expat](../../cmake/expat.cmake) is a separate pinned west project.
Only the reusable parser and its random salt provider are built. The
Janus GUI reader owns the page vocabulary and the file worker owns the
parser allocator. Disable DTDs and general entities in every build.

[TJpgDec](../../cmake/tjpgd.cmake), LVGL's copy of it, is built as a library of its own for
`gui/core/jpeg.c`. LVGL's option for it stays off: it adds an image decoder that is asked about every
picture LVGL opens and decodes on the GUI thread.

West fetches the pinned Espruino project by name. Only
`libs/misc/stepcount.c` enters `janus_motion_algorithms`. Services and the
motion test have private access to its header. Do not add that firmware's build
system or interpreter to the Zephyr module list. See [Motion](../architecture/services.md)
for the sampling contracts and the license.

The [companion's schemas](../../companion/proto/) become C during the build. Zephyr's
nanopb module generates it, with `protoc` from the `grpcio-tools` that setup pins. What
the watch keeps of each text and list is in the `.options` file next to the schema and
must match the length the schema gives. Only `companion/janus/` sees the headers.

## Inspect the output

Within a build directory, `zephyr/.config` gives resolved options,
`zephyr/zephyr.dts` gives the merged hardware description, `zephyr/zephyr.map`
shows placement and `zephyr/zephyr.elf` holds linked symbols. The JanusOS
and JBM builds for QEMU also compile `bridge/janus_bridge` on the host for
browser interaction and input replay. Check packaged resources separately.
A successful link does not guarantee a page was packed.

Use a distinct output directory for each program, board and configuration.
Generated files are diagnostic evidence. Change the source inputs to reproduce
a fix in a clean build.
