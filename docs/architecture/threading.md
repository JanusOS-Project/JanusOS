# Execution contexts

The safest way to review a callback is to identify who schedules it, who
executes it and which storage stays valid until it returns.

| Context | Work | Hand-off |
| --- | --- | --- |
| Interrupt | Acknowledge a device, capture completion or a sample | Signal a semaphore, queue work or feed the input driver |
| System work queue | Service state changes, periodic work, commands | Publish a topic or queue persistence |
| Heart rate's threads | The sensor's works out the pulse, up to 10 ms of each second; a work queue turns the light on and off and waits for the sensor | The system work queue queues work and never waits for either. Only before a restart does it wait for the light to go out |
| Storage worker | Serialized access to persistent state | Return results through completion callbacks |
| Bluetooth's threads and the link's | Receive, answer the peer, change the connection | Copy for the owner of an [endpoint](companion.md#the-link) and return |
| Application thread | Handle named events and compute state | Call the SDK using application-owned memory |
| GUI thread | Drain UI work, update navigation, run LVGL | Submit pixel buffers and observe completion |
| Resource preparation | Read and prepare requested data | Transfer a result with an explicit lifetime to the GUI |

## A GUI iteration

[The main loop](../../main/main.c) checks in with the watchdog, polls the
window manager and the port, then [the GUI](../../gui/core/gui.c) processes
input and scheduled work. A semaphore lets producers interrupt the wait.
The caller supplies an upper bound on sleep. A timer deadline can shorten it.

Never run the data center from an ISR. A publisher may wake an executor
immediately. Release locks the callback needs before handing off work. Avoid
waiting on any queue whose consumer must first wait for the caller.

## Commands to the Bluetooth controller

The controller has one queue for answers to commands and for data, in the
order they came. Zephyr's receive thread (`BT RX WQ`) takes the data, and the
driver has two buffers for it. A command that this very thread waits for is
never answered once three packets are in front of the answer: the driver waits
for a buffer, the thread for the answer, and after 10 s the host ends the
program with a kernel oops. A phone that sends an update is enough for that.

So nothing on that thread waits for the controller, nor for a buffer to put a
command in: neither [the link's](../../link/link_bt.c) callbacks for a
connection, a write or a pairing, nor what Zephyr does there by itself.

- The interval that the program prefers is asked for over L2CAP, which is data
  and no command (`CONFIG_BT_PERIPHERAL_PREFER_L2CAP_CPUP`). Zephyr asks for it
  5 s after each connection, in JBM as in JanusOS. JanusOS asks for others when
  the traffic stops or begins, which does not take the place of the first: it
  says nothing of a connection that was busy from the start.
- [The link's thread](../../link/phy.c) asks for longer packets and the 2M PHY.
- What the other end can do is asked for without waiting
  ([patch 0080](../../zephyr/patches.yml)).
- Its wish for another interval, and for a key, are answered without waiting.
  Each such command has a buffer, however many the link's thread and the others
  hold: `CONFIG_BT_BUF_CMD_TX_COUNT`, which the link sets.

What is left is Zephyr's own, and stays: it ends a connection from that thread
after an error (an ATT request without an answer for 30 s, an encryption that
failed, a packet the driver did not take, a connection it has no object for),
and tells the controller a phone's address at the end of a pairing. It takes a
client that writes without end at that very moment; the watch then restarts as
by any other reset.

The cases `busy` and `hasty` of [the life of a watch](../development/testing.md)
have a client that writes without end, and a controller whose answers are late.

## Lifetime and progress

Retain a transfer buffer until its completion or a driver-confirmed abort.
When a page disappears, cancel its work or check that the result still belongs
to that page. A stale result still needs cleanup. A watched worker must account
for deliberate long waits through [the watchdog contract](../../osal/include/osal/wdog.h).
Only opt out while blocked with no work. The cooperative watchdog
supervisor can extend its own wait after all clients opt out. A timed
wait remains supervised. Check in immediately after an event returns,
before processing new work. Keep a timeout that can detect a stall. For application termination
and reclamation see [Runtime](runtime.md).
