# Memory and ownership

## Watch memory

The SF32LB525 watch has two address windows onto the same 8 MiB of PSRAM.
The code window starts at `0x10000000` and the data window at `0x60000000`.
Counting both windows as separate capacity doubles the memory budget on paper.

| Region | Owner and constraint |
| --- | --- |
| Lower PSRAM during boot | JBM code and data. Keep the destination image clear of the running loader |
| Upper PSRAM after placement | JanusOS code. The image ends at the top of the code window |
| PSRAM below the application image | JanusOS data, stacks and allocated objects during execution |
| On-chip SRAM | Reserved uses include the boot trampoline, HCPU mailboxes, the EPIC staging area, the retained log (`LOG_RAM`, 68 KiB at `0x20050000`) and the code that runs in deep sleep (`PM_SRAM`, 16 KiB at `0x20061000`) |

The [board layout](../../boards/hk/hk10promax/psram.ld) and the
[application linker script](../../main/boards/hk10promax.ld) express these
constraints. The first link measures the image. The generated offset keeps
prebuilt and final links at the same code address so generated kernel tables
stay valid. The [MPU configuration](../../main/boards/hk10promax_mpu.c)
distinguishes image and data mappings. Check the actual map for each build.

## Allocations and lifetime

[OSAL's heap](../../osal/zephyr/mem.c) manages the space left after static
allocation. LVGL reserves its pool from it. Zephyr has a separate heap for
kernel allocations, including configurations with dynamic user stacks.
Do not add a pool's capacity a second time to its parent heap's footprint.

When measuring a feature, report static sections, live allocations, peak
temporary buffers and retained resources separately. Compare before launch,
during the largest transition and after eviction. A retained snapshot and
a live app have different lifetimes. See [Applications](applications.md).

As the panel goes off, `main` logs how little of OSAL's heap was free at the least, if that is
less than when it last said so: `heap: 3226016 of 7619840 bytes free, 3226016 at least since the
start`. Read that line first in the log of a watch on which a page was slow or did not open. It costs no
wakeup of its own. The simulator's `mem` tells the same at any time.

Any code that changes PSRAM availability must account for the active stack,
instruction fetches, interrupts and DMA. Placing only the entry function in
SRAM cannot guarantee safe execution while PSRAM is inaccessible.

## Retained fault records

JanusOS and JBM use the same fixed-size crash slot. On Cortex-M with
Zephyr extra exception information, the fatal hook receives a handler-stack
copy. Use the saved process stack pointer for thread faults and the fault
status captured on entry, before the decoder clears sticky bits. A handler
fault, missing context or out-of-range stack pointer yields no thread stack
bytes. The register snapshot remains useful in those cases.

The last 48 bytes of the slot belong to no record. A program leaves the key of a client
that the watch's user has allowed there, right before it restarts the watch
([the link's session](link-session.md#over-a-restart)). The next program takes and wipes
it. It is a secret: no reader of the log or of the crash record gives it out.
