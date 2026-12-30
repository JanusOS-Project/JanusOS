# Layers and dependencies

The build enforces most boundaries through CMake targets. The root
[CMakeLists.txt](../../CMakeLists.txt) selects layers. Each layer declares
what it can include in its own CMake file.
[The layer helper](../../cmake/janus_layer.cmake) collects sources and passes
Zephyr compiler flags and C library headers separately from kernel headers.

| Consumer | Allowed route | Reason |
| --- | --- | --- |
| Application code | SDK and its public ABI | Keep kernel and LVGL pointers out of the application contract |
| System application descriptors | Runtime and data center | Register entry points, memory and topics before launch |
| Window manager | GUI, app registry, runtime, data center, power policy, trace, OSAL | Coordinate foreground policy without owning peripherals |
| GUI | LVGL, resources, bindings, ABI, data center, OSAL and private backends | Keep view creation on one thread and isolate file access |
| Services | OSAL, data center, storage, power policy and service backends; boot, DFU, link and trace with their options. Its start only: the companion's | Share state and commands independently of screen lifetime |
| Link | OSAL, DFU, power policy and Zephyr's Bluetooth; trace with its option | Carry bytes between a peer and an owner, for JBM as well. What it has to say goes through calls that the services give it: it knows no topic and no store |
| Companion protocols | The companion's public headers, OSAL, their own encoding | Say what the features offer without knowing where it comes from |
| Companion host and features | Data center, OSAL, resources; the link's endpoint contract in the host alone | Offer a phone what the system has, whatever protocol and transport it uses |
| Runtime | ABI, isolation backend, data center and OSAL | Validate application calls at one boundary |
| Power policy | C library | Define latency budgets and idle decisions independently of the clock controller |
| Hardware backends and ports | Power policy and Zephyr PM | Express workload requirements and select supported sleep and performance states |
| Data center | OSAL | Deliver data without knowing about screens or devices |

## Integration points

The two application entry points choose the required libraries. Drivers,
ports, OSAL's Zephyr backend and runtime isolation can use kernel APIs.
The GUI file adapter and individual service backends are separate targets
with private Zephyr dependencies. The watch-face engine has a narrow storage
dependency compiled with `STO_NEVER_WAIT`. Do not use it as a general route
from a page to a service.

[`companion/start/`](../../companion/start/) is the only target that sees both a
companion protocol and the link. Services call it once at startup. After that the
[companion](companion.md) and the services meet in the data center alone.

When adding an include, check the dependency from the consuming target.
Use a private dependency for implementation details and a public dependency
only when a public header needs it. Look at [the SDK](../../sdk/CMakeLists.txt)
for an example of linking a syscall implementation without exporting its
include paths. JBM also checks its [layer boundaries](../../cmake/jbm_layer_check.cmake)
at configuration time.
