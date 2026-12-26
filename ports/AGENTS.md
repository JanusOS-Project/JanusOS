# Platform integration

Use the default port for shared firmware behavior. Keep host libraries in
the host runner and simulator-specific hardware in its adapter.

- Keep the QEMU bridge common to both images. Isolate launcher commands in JanusOS.
- Keep bridge message formats, input units and command handlers synchronized.
- Keep the simulator's page to what the firmware has. A control carries its lines
  (`data-send`) and the value it shows (`data-from`), which the firmware sends back
  (`screen_value()`). Remove it with the command it was for, and give each text both languages.
  Move the board's pins for a key or the crown, never a page or a layer
  ([the simulator's page](../docs/development/testing.md#the-simulators-page)).
- Keep the page's server on `127.0.0.1` by default and closed to other sites' pages.
- Use Zephyr CPUFreq and CPU load for adaptive ports. Stop sampling on blank,
  reset measurement after transitions and respect busy device ownership.
- Respect the GUI owner when moving input into a simulated display.
- Hand key and crown input to WM's routing entry. Do not call the launcher
  or another system surface from the port.
- Tell WM with `wm_crown_key()` when the crown's key goes down and comes up, before the events
  of the same poll, also for a press that only wakes the screen. Send every contact of the
  crown. WM decides which belong to a press.
- Send the side key's press as it comes up before the power menu's hold, and tell WM with
  `wm_side_key()` when it goes down for one and, after the press, that it is up.
- Use bounded waits on console events in bridge scripts. Reserve fixed delays for input timing.
- Keep scripts and shots on the board's clock. The board must take input for them only in the
  bridge's answers, and wait for the bridge only in the semihosting read that stops its clock
  ([script time](../docs/development/testing.md#script-time)). Only a board with a radio (`--hci`)
  goes by the host's: its controller is a program that cannot stand still with it.

## Verification

Run the QEMU smoke and bridge tests. Check the first frame,
input delivery, disconnect and clean shutdown. After a change of the page run `sim_page`,
`qemu_sim_page` and `jbm_q_sim_page`, and look at it in both languages.

Review [Debugging](../docs/development/debugging.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
