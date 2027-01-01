# Data center

The data center connects producers to consumers without passing service or
LVGL objects between them. The [public header](../../datacenter/include/datacenter/datacenter.h)
defines four delivery contracts.

| Kind | Choose it for | Behavior under load |
| --- | --- | --- |
| State | Current battery level | The latest value wins. An observer can miss intermediate values |
| Event | A tap with a named callback | Per-subscriber FIFO. The oldest entry is dropped when full |
| Query | A variable-size answer | The owner fills caller-provided storage on demand |
| Command | A requested change with a result | The handler and reply run on their respective executors. Allow for timeout |

## When the screen changes state

`main_screen_state` publishes `dc_system_screen`. The power service receives
it on the system queue and selects the appropriate charging limit. Moving
charger access into the display callback would tie an input or display
operation to a device transaction and duplicate service policy.

`power/battery.supply` reports unknown, battery or external power.
`power/battery.charging` reports current flow or charge completion.
`settings/display` holds persistent preferences. Consumers of the actual
timeout, brightness, wrist gestures and discovery speed subscribe to
`power/profile`. Change saving through `power/saver_set` with just the
`DC_SAVER_ON` bit. The service validates the request against the current
power source at execution time.

## Extending the contract

Define payloads, capacities and field descriptions alongside the topic.
Field names are consumed by bindings and diagnostic tools. Include new
topics in the table assembled before `dc_init`. Check that the table has
unique names and suitable payload sizes. Test delivery on a delayed executor.

A subscription's executor determines where its callback runs. A worker can
use `dc_exec_create_workq`. The GUI drives a bounded slice of its own executor.
Never call the data center in interrupt context. Account for queued work and
callback arguments when an owner unsubscribes. See [Adding a service](../guides/adding-a-service.md).

## Ask instead of subscribe

A state is a value everybody gets a copy of. What is too long for that, or depends on
the question, is a query. The owner writes the answer into the caller's buffer, on the
caller's thread:

| Query | Key | Answer |
| --- | --- | --- |
| `health/history` | A moment | The [buckets of steps](services.md#activity-history) from there on, as many as fit, and the key to go on with |
| `health/hr_history` | A moment | The same for the [heart rate](heart-rate.md#the-history) |
| `time/zone` | A zone's name and a moment | Its offset from UTC then. `DC_ENODATA` for a zone the watch does not know |

A long answer is read in pages. Each names the key of the next one, so the owner
keeps nothing for a reader that never comes back.

## Series

A field of a state can be a short row of values, `DC_U16S`: an array of `uint16_t` in the payload,
as long as it is declared. It is for what is drawn as a whole, such as the steps of 24 hours. A page
binds it as it binds a number, to an element that takes a series
([`Bars`](ui-format.md#values-as-shapes)); a label or a `When` cannot. The element is told once the
values are others, not when the state is published with the same ones. Scripts print it as numbers with
commas between and do not set it. What is longer than fits a state, or has more to an entry than one number,
is a query.

## Health topics

The health service publishes `health/raise` as an event. Its `at_ms` field
is the estimated uptime of the confirming accelerometer sample. The GUI
discards stale requests, so a delayed callback cannot wake a later blank
screen. The current step total remains a separate `health/steps` state. Its goal
is the setting `settings/health`, changed with `settings/health_set`.
The topics of the [heart rate](heart-rate.md#what-a-reading-is) are there on every watch, and
on one without the sensor none of them ever has a value: `health/hr_measure` has one if and only
if there is a sensor, and `health/hr_live` is answered with `DC_ENOENT` without one.
The `health/turn` event says that a wrist has begun to turn toward its
wearer on a blank display, so that the panel can be made [ready](power-management.md#power-before-the-light),
and with `over` that this came to nothing.
The `health/lower` event carries the start and confirmation times of
a sustained turn away, or of a hand that is put back, with `put_back`. A cancellation retracts the event with the same
confirmation time if it is still pending. Both clocks wrap at 32 bits.
