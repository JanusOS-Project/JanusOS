# Transport

The link carries protocol and program messages for both firmware images.
Keep session policy and persistent operations with the receiving program.

- Respect callback context and document how long incoming buffers remain valid.
- Bound pending data and handle a peer disconnecting with work outstanding.
- Keep the simulated peer and browser behavior aligned with the transport contract.
- Keep the radio in `link_bt.c`: only it advertises, asks for connection parameters and owns
  the thread. A GATT service for another client is an endpoint (`link/endpoint.h`) in a file of
  its own, with a listener's bit in `peer.h`. Count every listener where one is asked about.
- Add a service behind the serial one in the attribute table. JBM answers at the same
  address with the serial one alone, and phones and browsers remember handles.
- Give a descriptor for notifications its own functions. The host's own one restores a
  bonded phone's subscription without a request.
- Who may use the serial service is `dfu/session.c`'s to say. `client.c` gives it the time, random
  bytes and the question, and ends the connection it wants ended.
- The watch asks its user one thing at a time. Take the place in `question.c` before a question and
  give it back as it is over.
- Keep a program that does not know the watch's bonds away from an address that a phone has a key for:
  JBM and a RAM image have their own ([three addresses](../docs/architecture/link-session.md#three-addresses)).
- Say in `link_stop()` which program comes next. Leave a client's key for JBM or JanusOS only.
- Call the owner of an endpoint, the pairing's and the client's calls without a spinlock and without
  `s_lock`. End connections, answer pairings and delete bonds on the link's thread only.
- Do not wait for the Bluetooth host or the controller without an end while `s_lock` is held. Anybody
  can connect with a radio that acknowledges nothing, and the watchdog resets the board after 4 s.
- Do not take the link's lock, or call what takes it, on Zephyr's system work queue. `notify.c` waits
  for that queue with the lock held.
- A connection can end in the middle of any call. Repeat `qemu_link_lost` and
  `qemu_link_forget_one` a hundred times after a change to sending or to ending one: the faults
  they found came once in some hundred connections.
- Without `CONFIG_JANUS_COMPANION` nothing may change on the air. JBM shares these files, and
  their timing was tuned on a watch.

## Verification

Run JBM transfer scenarios and browser tests. Exercise connect, cancellation,
partial output, disconnect and reconnect with no stale session data.
Run `tests/bluetooth_pm/` after a change to `peer.c` or to the patches of Zephyr's Bluetooth host,
`tests/link/` after one to `client.c`, `notify.c` or `question.c`, and the CTests labelled
`companion` in both builds with a radio, with and without the companion
([testing](../docs/development/testing.md#a-phone-for-qemu)). The slow connection, retained
idle and the watch's controller cannot be tested in QEMU.

Review [Firmware updates](../docs/architecture/firmware-update.md), the
[companion link](../docs/architecture/companion.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
