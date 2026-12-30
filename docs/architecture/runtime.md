# Runtime and isolation

The application manager chooses what should run. The runtime creates and
controls the execution context. Its [application contract](../../runtime/include/runtime/app.h)
describes memory blocks, entry arguments and permitted topics. The caller
keeps the memory and topic descriptors alive through deletion.

Pages deliver [typed actions](ui-format.md) using the existing application
event layout. `RTM_EVENT_VALUE_CHANGED` carries, as decimal text, a switch's
new state (0 or 1), the zero-based index of an `options` `Picker` or the
signed value of a range `Picker`. Existing event numbers, call numbers and
packet sizes are unchanged.

## From a handler to a state update

1. A named event reaches the application's bounded inbox. The oldest queued
   event is dropped on overflow. The runtime exposes a dropped-event count.
2. The [SDK](../../sdk/include/sdk/sdk.h) dispatches the matching handler
   on the application thread. The application publishes an application-local
   state name and a fixed-size value.
3. The [call dispatcher](../../runtime/calls.c) resolves the calling application,
   validates arguments and uses the application's declared topics. Copy user
   memory through the isolation boundary before using it in kernel code.
4. The data center wakes interested executors. The GUI can update the view
   without running application code on the GUI thread.

## Lifetime

Create, start, suspend and resume are separate operations. On exit, kill or
fault, observe completion and the recorded reason before deleting the handle.
Reclaim stacks and execution objects only when the thread can no longer use
them. A hidden page by itself says nothing about thread termination.

## Protection depends on the target

The [isolation backend](../../runtime/isolation/) implements domains, user
memory validation and syscall entry. With `CONFIG_USERSPACE` enabled,
`janus_app_memory` generates partitions for registered application libraries.
Without it the build does not provide per-application memory protection.
The QEMU board enables userspace for the runtime tests. Run the
[isolation tests](../../tests/isolation/) on a protected build and inspect
the target configuration and MPU layout when assessing a board.

Keep ABI numbers stable in [the shared header](../../runtime/abi/include/runtime/abi.h).
Test unknown calls, invalid sizes, inaccessible memory, termination and a
second launch after cleanup.
