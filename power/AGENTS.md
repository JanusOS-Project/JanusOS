# Portable power policy

Keep decisions here and hardware operations in the owning driver, SoC or
port. This layer must compile without kernel, board or LVGL headers. Supply
measurements and state explicitly. Do not create a timer or worker here.

- Document units, validity, counter wrap and saturation for each input.
- Keep user preferences separate from effective limits. Test both edges of
  every battery band, including the recovery margin and disabled thresholds.
- Keep latency requests independent. A client releases only its own request.
  Permission to downclock does not imply permission to suspend a device.
- Keep load thresholds independent of CPU rates. Test strict equality, sustained
  low load, invalid samples, interaction renewal and the wrapping timebase.
- A forecast can shorten the expected idle budget, but must never schedule a
  wake. Treat unknown costs and failed transitions conservatively.

## Verification

Run [the policy tests](../tests/power_policy/) on both QEMU boards, then the
affected service and display tests. Check battery prompts with the QEMU
watch. Measure clock changes, wake latency and retained memory on hardware
before changing a board's idle policy. CPU residency alone cannot establish
whole-device energy consumption.

Review [Power management](../docs/architecture/power-management.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
