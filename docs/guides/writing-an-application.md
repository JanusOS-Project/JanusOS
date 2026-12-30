# Write a built-in application

Start with the applications of the tests: their
[descriptors](../../tests/apps/hello/hello.c), their
[application thread](../../tests/apps/hello/app/main.c) and a
[packaged page](../../tests/apps/hello0/main.xml). Four entries use the same
implementation with independent identities. They are built like any other
application, into a firmware for tests only
([below](#try-the-example)). For a single app, use one name such as `counter`
throughout.

## Build and register

1. Put the entry point in `apps/counter/app/main.c`. Keep shared payload
   definitions in `apps/counter/`. Use fixed-size fields that match the
   data center schema. Application code includes the SDK.
2. Add `janus_app(counter)` to [apps/CMakeLists.txt](../../apps/CMakeLists.txt).
   This builds the private library and registers its memory requirements.
   Use `CODE` only to reuse a different implementation directory.
3. Define the privileged descriptor outside `app/`. Provide its name, entry
   point, pages, state topic list and event topic. Use `DC_STATE_DEFINE` for
   state and `RTM_APP_EVENTS_DEFINE` for the UI event channel. The scoped
   state topic `counter/main` is published as `main` from the SDK.
4. Register the immutable descriptor in [apps_builtin](../../apps/builtin.c),
   whose order is the launcher's. Declare a home page. An application stands
   on the horizontal strip as well, right of the watch face, with its root page
   or, without one, its home page. Use `APP_NO_ROOT` for launcher-only apps.
   An app that is nothing without the phone names the
   [feature it needs](../architecture/phone-features.md#a-destination) in
   `.needs`. The system then opens it, holds it while the phone cannot, and
   tells the user why. The app's code does nothing about it.
5. [Add the page](adding-a-page.md) under the app's own identity. Check the
   packaged path even when several entries share code.

## Try the example

```sh
west build -b mps2/an521/cpu0/janus -d build/apps main -- -DCONFIG_JANUS_TEST_APPS=y
west build -d build/apps -t serve
```

The [page of the simulator](http://127.0.0.1:8081) has the four applications on
the strip and in the launcher.

## Run and verify

Publish initial state before `sdk_run`. Terminate the handler table with a
null entry. Match the callback name of each Janus XML action, such as
`onTap="tap"`, to that handler table. Handle SDK errors
and respect the [runtime boundary](../architecture/runtime.md).

Test catalog validation, first launch, event delivery, Back, suspension and
re-entry. For `APP_RESTARTABLE` explicitly reset or restore static state.
Force reclamation, start the app again and verify the old instance cannot
deliver events. Check that enumerating the catalog starts no threads.
