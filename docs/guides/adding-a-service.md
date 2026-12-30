# Add a system service

Follow [the time service](../../services/time/) from its topic declarations
to its platform adapter. A service owns policy and publishes data independently
of whether a view is visible.

1. Choose the [delivery contract](../architecture/datacenter.md). Use a
   state for a current reading, an event for an occurrence, a query for an
   answer and a command for an operation with a result.
2. Declare shared payloads and fields in the topic headers. Define the topic
   in [datacenter/topics](../../datacenter/topics/) and register system
   topics in [the table](../../datacenter/topics/topics.c).
3. Put policy under `services/<name>/` and hardware access in its private
   `zephyr/` backend where needed. Use the appropriate device subsystem.
   Keep the public payload free of device pointers.
4. Hook startup into [services_start](../../services/core/start.c) after its
   prerequisites. Publish a defined initial state. Schedule slow operations
   on an appropriate executor and specify what happens on timeout.
5. If boot depends on persisted settings, define a bounded wait and a
   deterministic choice of defaults. Handle a late read without undoing
   a newer user change.

Test the producer with simulated hardware, delayed replies, unavailable
devices and a consumer that unsubscribes. Verify the service works without
a GUI and across screen state changes. Add cases to
[service tests](../../tests/services/) and check the resulting topic from
a simulator. See [Services](../architecture/services.md).
