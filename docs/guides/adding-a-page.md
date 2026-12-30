# Add an application page

Use [the second page of `hello0`](../../tests/apps/hello0/second.xml) as a
working example: an application of the tests, which build it and go through
its pages ([Testing](../development/testing.md)). Each page has a local name, a logical path and a complete
[Janus XML](../architecture/ui-format.md) document.

1. Create `apps/counter/second.xml` alongside the application's other pages.
2. Add the pair `"second"` and `"S:apps/counter/second.xml"` to its
   `apps_page` array. Check that `npages` includes the entry.
3. Set `page="second"` on the button in the parent page. Use an action
   such as `onTap="tap"` for a button handled by the application's event
   topic and SDK handler table.
4. Optionally, give the new page a button with `close="true"`, which
   closes it as the edge swipe does, after its action is published.
   [The second page of `hello3`](../../tests/apps/hello3/second.xml) has one.

A parent page could use this layout.

```xml
<Page version="2" as="Stack" width="100%" height="100%" direction="column">
  <Label bind="main.count" format="tapped %d" textStyle="footnote"/>
  <Button id="tap" onTap="tap">
    <Label text="Tap" textStyle="button"/>
  </Button>
  <Button id="next" page="second">
    <Label text="Next" textStyle="button"/>
  </Button>
</Page>
```

Text without a `textStyle` uses the root's default style, `body`. A page
names text styles or font families, never a font file; a
`<Font family=… size=…>` resource is for a size or weight no style has.

Here `main.count` is application-local. Add the same binding to the
second page to show the same state there. A system field such as
`power/battery.percent` is qualified by topic. Keep stack operations in
[window management](../architecture/window-management.md).

Rebuild the resource image and, in a build with the resource editor, check for
stale [overrides](../architecture/resources.md).
Open the page, change the value, navigate back and repeat. Verify cancellation
during open, stack depth limits and missing resources. A system page follows
the `pm_sys_page` contract and has no application thread.
