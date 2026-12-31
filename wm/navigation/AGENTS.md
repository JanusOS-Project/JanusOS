# Navigation transactions

Coordinate app admission, page readiness and visibility through caller-owned
transaction tokens. Prediction may reserve work without activating an app.

- Reject invalid tokens and callbacks from an obsolete generation.
- Preserve the previous destination until a replacement can commit safely.
- Keep one launch while its destination waits for the phone and while it runs. `nav_follow()`
  changes what is in its box, in one turn and only at rest; the token, the layer and the box stay.
- Have a system surface say what its page shows (`prepare`) before each build of that page for a
  launch, and before no other.
- Build a page ahead (`nav_ahead()`) where a launch must not fail once it has begun. It is on no
  layer, changes nothing in sight, and is one at a time.
- Keep cancellation, leaving a committed destination and overlay dismissal distinct.
- Open a destination from the watch face as a visit (`visit.c`), which goes back to the face. Whatever
  else takes the screen ends it first, by `visit_end()`.

## Verification

Reverse an opening gesture, issue a second selection and simulate an app exit.
Check that only the current token can change the foreground. For a destination with `.needs`, have
the phone come and go in each step of a launch.

Review [Navigation](../../docs/architecture/window-management.md) and the
[repository instructions](../../AGENTS.md) when changing this contract.
