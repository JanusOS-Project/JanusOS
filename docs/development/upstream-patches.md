# Maintaining upstream patches

[The west manifest](../../manifest/west.yml) selects dependency revisions.
[The patch series](../../zephyr/patches.yml) describes changes on top of
those revisions. Use it for fixes to Zephyr, its SoC support and other
managed modules. Project drivers and board descriptions live directly in
JanusOS.

## Inspect the series

After [setup](getting-started.md), run this from the project root.

```sh
west patch -l ../zephyr/patches.yml -b ../zephyr/patches list
```

West resolves these paths from the manifest directory. The module field
uses a workspace path such as `third_party/zephyr`. The project's own
`zephyr/` directory contains module metadata and patches.

The graphics stack has two patch targets. Changes to Zephyr's module
integration use `third_party/zephyr`. Rendering fixes belong to the west
LVGL project at `third_party/modules/lib/gui/lvgl`. Keep their patches
in `zephyr/patches/zephyr/` and `zephyr/patches/lvgl/`, respectively.
Exercise both the standard Zephyr display integration and JanusOS's
library-only configuration after changing either target.

## Prepare a change

1. Reproduce the issue on the pinned revision with the existing series.
   Identify the first failing operation and a test that detects it.
2. Work in an isolated dependency checkout. Separate the existing series
   from the new change. Export only the intended delta as a Git patch under
   `zephyr/patches/<module>/`. Keep independent fixes in independent patches.
3. Add its relative path, SHA-256 digest, workspace module path, authorship
   metadata, upstreamability and explanation to the manifest. Follow adjacent
   entries for field names. Recompute the digest after any edit.
4. Run `tools/setup.sh` in a fresh checkout and verify affected targets.
   Confirm that a second setup recognizes the applied series. Include the
   regression case and results with the change.
5. When updating pins, remove fixes now included upstream. Regenerate
   dependent patches and digests and repeat the clean installation check.

## Troubleshooting a divergent dependency

[Setup](../../tools/setup.sh) applies the ordered series to a temporary Git
index to compare expected tracked contents. Setup checks each module before applying any
patches. A new, clean module receives its own patches even if other modules
already have their complete series. Partial or unexpected changes within a
module require review.
Inspect status, staged and unstaged diffs, and untracked files in each
affected module. Preserve local work and reproduce in a fresh checkout
before deciding how to reconcile it. A reverse check of one patch can fail
when a later patch changed the same lines. Avoid resetting a shared workspace.
