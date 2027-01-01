# Transitions and motion

The interaction owns its zero-initialized motion state. Keep the animation
mechanism separate from navigation and gesture policy.

- Preserve position and meaningful velocity when retargeting direct manipulation.
- Treat a final callback as capable of freeing the owner or starting another motion.
- Distinguish stopping, finishing and settling. Release resources exactly once on each path.
- A press settles a slide: over for its caller at once, without a jump on the screen.
  The press shows in the page's picture in the next frame.
- Take the stills of both pages as a slide starts, and give each back on every path it can end
  by, after its caller has been told. What a slide itself hides, shows and moves is no change
  of a page: keep it between `gui_still_quiet()` calls.
- A sheet moves whole screens and loads the one it leads to. Turn one round where it is instead of
  starting another.
- How dark the screen below a sheet is follows from the sheet's place, never from time or from the
  way it goes.
- Leave the view of a sheet out of what is drawn into a page's picture: it is on that very screen.
- Cover the screen with pictures in every frame of a slide, however fast slides follow one another.

## Verification

Run two independent motions, interrupt each direction and retarget near an
endpoint. Verify final values, callback counts and removal of obsolete state.

Review [Motion](../../docs/architecture/graphics.md) and the
[repository instructions](../../AGENTS.md) when changing this contract.
