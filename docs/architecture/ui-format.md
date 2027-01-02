# Janus XML

All Janus pages use this format. Distribute firmware and system resources
together. The package tool checks the document version. The device checks
the complete grammar, including overrides. A legacy component or an unknown
version reports `expected Janus Page version 2`. Convert the source before
using that package again.

A UTF-8 document defines a single page. The XML vocabulary is owned by
Janus. Changes in the renderer do not change the meaning of a package.
The package path identifies a component. A local identifier identifies
a widget within that component.

```xml
<Page version="2" id="main" width="100%" height="100%">
  <Resources>
    <Color id="ink" value="0xffffff"/>
    <Number id="inset" value="12"/>
    <Font id="hero" textStyle="numeralLarge" size="84"/>
    <Style id="note" textColor="#ink" textStyle="footnote"/>
  </Resources>
  <Stack direction="column" gap="8" padding="#inset" style="note">
    <Label bind="time/clock.hour" format="%02d" font="hero"/>
    <Button id="tap" onTap="tap">
      <Label text="Tap" textStyle="button"/>
    </Button>
    <NavigationRow text="@settings.about" page="about"/>
  </Stack>
</Page>
```

## Compatibility

The root must be `Page` with the exact version `2`. Names are case
sensitive. An old `component` document, a page of version 1, which named
font files, and a page with a missing or unsupported version are
incompatible. A rejected override remains an error. Do not quietly load the
underlying page. Publish the page and its dependencies together using the
[resource rules](resources.md). An installed system image needs matching
resources or, in a build that reads them, a complete set of compatible
overrides.

Only whitespace is allowed between elements. Use attributes for values.
XML comments, predefined character escapes and numeric character references
are accepted. DTDs, external entities, processing instructions, embedded
NULs and declarations of other encodings are rejected. The loader reports
the failing line. It never interprets a value as executable code.

## Page structure

`Page` is itself a widget. Its default kind is `Container`. The optional
`as` selects another kind without adding an extra parent. A single optional
`Resources` block precedes children. Entries are local to this page, are
identified by `id` and must be defined before use. The page root can use
its own resources. Its attributes resolve after the local declarations.

| Entry | Meaning |
| --- | --- |
| `Color` | `value` is an RGB value such as `0xff9f0a`. |
| `Number` | `value` is a signed decimal integer. |
| `Font` | Either `textStyle`, a text style's fonts at the style's size or at `size`, or `family`, that family first, with `weight` (100 to 900, default 400), `tnum` and a required `size` in pixels. The families of the page's language follow in both cases. A `Font` never names a file. |
| `ImageSource` | `src` names an image file under a resource root. |
| `Style` | A set of presentation properties reusable by name. |

Use `#id` for a typed number or color. Write a font, text style or image
name directly. Use `style="base accent"` to layer named styles in order.
Local properties take precedence. A `When` child with `bind`, `equals` and
`style` attaches the named style while its subject matches. With
`hidden="true"` in place of `style` it takes its element away. An integer
subject matches an `equals` that is an integer from -32,768 to 32,767 or
names a `Number`. A text subject, a `DC_STR` field, matches an `equals`
with exactly the same text, compared as bytes, and follows each change of
the field. The reader cannot tell the two kinds of field apart, so it
accepts any text in `equals`, except that `#id` must still name a `Number`.
Text that is not an integer on an integer subject fails the page when the
GUI builds it, and the GUI logs the line of the `When`. State-specific
colors use separate attributes. XML namespace prefixes have
no special meaning.

`opacity` is that of an element and everything in it, from 0, not drawn,
to 255, as it is. An element that is not drawn keeps its place and still
takes taps. To show one of two elements in one place, set the `opacity` in
a `Style`, `hidden` with 0 or `shown` with 255, and attach the other with a
`When`. Both share a `Container`.

An element that is hidden with `<When bind="phone/link.state" equals="0"
hidden="true"/>` is gone while that matches: it takes neither place nor
taps, its siblings close up, and a list ends earlier. A finger that is on it as
it goes, or on something in it, taps nothing any more. It is gone while any
of its `When`s of this kind matches, so one for each value leaves it for the
rest. `hidden` with `style` on one `When` fails the page with `conflicting
properties`, as `hidden` does on the page's own element, which is not the
page's to hide. `hidden="false"` alone is no action, `invalid attribute`. Do not
hide a crown target while it is the one in use.

Text is set by text style, never by file. `textStyle` on an element or a
`Style` sets the style's fonts for the page's language, its letter spacing
and its line spacing, 0 when the style has none; a `letterSpacing` or
`lineSpacing` beside it wins. `font` names a page `Font` or a built-in
`montserrat_14`, `_16`, `_24` or `_32` and sets the font only. `font` and
`textStyle` on one element conflict. The root of a page has text style
`body` unless it names a text style or a font itself, below every `Style`
and attribute of the root, so text that names nothing is `body`. A
component included with `Use` gets no default and inherits from where it
is used. The reader checks the form of a style or family name; the
resource worker resolves it against the font catalog, and an unknown one
fails the page with the line of its declaration. See
[fonts and text](text-fonts.md#page-markup).

## Controls

| Kind | Use |
| --- | --- |
| `Container`, `Stack`, `Scroll` | Position children explicitly, lay them out along an axis or expose a viewport that [scrolls](input.md#how-content-moves). |
| `Label`, `Image`, `Button`, `Spacer` | Display text, an image, a pressable group or layout space. |
| `List`, `Section`, `Row`, `Header` | Group rows and headings. |
| `NavigationRow`, `ValueRow` | Show a destination with a disclosure indicator or a label with a trailing value. |
| `Switch`, `Picker` | [Show or edit a boolean](#the-switch), or pick from a newline-delimited set of `options` or from a numeric range `min` to `max`. |
| `Use` | Instantiate a named sibling component using `component`. |
| `Repeat` | Repeat its one child for each item of a `source` file. See [repeated rows](#repeated-rows). |
| `Complication`, `Ring`, `Bar` | Render what a [watch face slot](../guides/creating-a-watchface.md#what-a-slot-shows) shows, and its amount as an arc or a line. |
| `Gauge`, `Slider`, `Bars` | Show a value as a part of a whole, [let it be set](#values-as-shapes), or show a series of values. |
| `Fade`, `Marquee`, `Picture` | [Show what comes and goes, a long line, or a picture that code makes](#what-moves-by-itself). |

A `Use` target must already be registered in the same directory. It
cannot have application-local subjects. The consumer holds that exact
revision while it lives. Four nested uses and the same 256 element
budget across all expanded children bound the work.

A registered Janus widget may add its own attributes and creation routine.
Its name and declared attributes are checked before use. The resource may
never name a renderer class or register its own code.

### Registered widgets

| Name | Attributes | What it is |
| --- | --- | --- |
| `Breath` | `bind`, `minutesBind`, `petal`, `restPetal`, `restY` | The flower of a [breathing](breathing.md) session |
| `Heart` | `bind`, `beating`, `resting` | A heart that beats at a rate |

`Breath` runs by the uptime in ms at which the session began, the integer subject `bind`, for as
many minutes as `minutesBind` says; at 0 it is at rest. `petal` is the radius of an open circle
in px, and as far is its center from the middle. `restPetal` is the same for the flower at rest
and `restY` how far below the middle of the element that lies. It paints black where the flower
is not. Its children are the words: they are as opaque as the moment of the breath has it, and
not seen at rest.

`Heart` beats at the integer subject `bind`, in beats a minute, and is at rest at 0. At the top of a
beat it is as wide as the element, at rest 84 % of that. `beating` and `resting` are its colors, as
any color; it paints black around itself. Where it is in a beat follows from how much of beats has
passed ([gui/heartbeat.h](../../gui/include/gui/heartbeat.h)), so that another rate neither leaves
one out nor has one twice, and its size never jumps. It asks for frames only while it swells and
shrinks, for 54 % of a beat; one timer waits for the next. Of the screen only its own box is drawn
again. Out of sight and in the dark neither goes on.

An attribute that names a subject as `bind` does looks it up with `loader_attr_subject()`. A page
that names one it does not have fails, as with `bind`.

### The switch

A `Switch` is a capsule with a white disc that moves from the left end, off, to the
right one, on, when the value of `bind` changes or it is tapped. It is on at 1. The
capsule is dark gray, 0x39393d, and green, 0x30d158, when on, unless the page gives it a
`background` and a `checkedBackground`. The disc keeps 3 px from the edge at any size.
In a row that takes the tap as a whole, give it `clickable="false"` and the row an
`onTap`, and let the controller change what the switch is bound to.

### Values as shapes

`Gauge` shows an integer between two others. `kind="ring"` is an arc that goes round from
the top, `kind="bar"`, the default, a capsule that fills from the left. `bind` is the value,
`min` and `max` are its ends, 0 and 100 by default, and `maxBind` an integer subject in the place of
`max`. A value outside is drawn as the end it is past, and a maximum not above the minimum as
nothing. `color` is what is filled, white by default, `trackColor` what is not, which shows nothing
of its own without it, and `thickness` the width of a ring's line, 8 px by default. A change of the
value moves there in 0.3 s; `animated="false"` jumps. At rest any value above the minimum shows at least
one px, or degree, and only the maximum all of them. On its way to an end a shape is there as soon as less
than one is left: the motion may take another 0.2 s to come to rest, and the last px would
stay alone for as long. A ring opens from empty in 0.9 s, once the page
that shows it is in sight, and in the pictures of a slide it is empty. Nothing moves on a page that is
hidden or in the dark: what changes there is at its end at once.

A bar with `direction="column"` fills from the bottom. Its `radius` is that of its corners. By default it
is a capsule, and what is filled ends round, too; with smaller corners it ends straight. Without
`width` and `height` a shape is as large as its parent. A ring touches the sides of its element. The
page draws only what a change of the value covers; the whole ring once as its first half
fills or no longer is full.

`Slider` is the bar for a value that is to be set. A finger anywhere on it moves the value by as much
as the finger moves, and the crown moves it by `step`, 1 by default, for each detent if it is
a [crown target](input.md#sliders). It has the attributes of the bar and `onChange`, which gets the
new value in decimal, at most every 50 ms while it moves and always the last one, also as the page
closes or the screen goes off. The bar shows the value under the finger, and what `bind` says once
neither has moved it for 1 s: a service that answers late does not pull it back. The controller
publishes what it makes of a value. A Slider whose service is silent goes back after that second. Its
values end at 32,767, whatever `maxBind` says, and a `maxBind` below the value takes it along without an
`onChange`.

`Bars` shows a [series](datacenter.md#series), a column for each entry, side by side with `gap`
between. `max` or `maxBind` is the value of a full column; without one it is the highest
of the entries. `color` is the columns', `emptyColor` that of the stub that an entry of 0 has.
`mark` is a value at which a thin line crosses the whole, or `markBind` a subject with it. An entry
above the maximum is drawn as a full column, and with a maximum of 0 or less every entry is one of 0.
The line is white and dashed. A mark above the highest entry is the value of a full column where the
page names no maximum, so that the line shows; above a maximum that is named it does not. `radius`
rounds the tops, not the feet, and any entry but 0 is at least so high that its top is whole.
`fromBind` is a second series, as long as the first, with the value each column begins at: for a
range, as the lowest and the highest heart rate of an hour. Such a column is round at both ends, and one
that would be lower than that leaves room for is a dot in the middle of its range, also where both
are the same. An entry of 0 stays one without a column, whatever it begins at. Two
`Bars` one over the other with the same maximum give some of the columns a color of their own.

None of the three makes an object per part or a layer of its own: each draws itself, and
only what changed. The reader reports these at the line of the element:

| Case | Diagnostic |
| --- | --- |
| One without `bind`, or an attribute that belongs to another of them: `min`, `direction` or `trackColor` on `Bars`, `mark` on a `Gauge`, `kind` on a `Slider` | `invalid attribute` |
| `max` with `maxBind`, or `mark` with `markBind`; `thickness` on a bar, `direction` on a ring; `step` without `crown="true"` | `conflicting properties` |
| A `max` that is not above `min`, each as written or by default, or below 1 for `Bars`; `min` or `max` outside -9,999 to 32,767, `mark` outside 0 to 32,767, `step` outside 1 to 32,767, `thickness` outside 1 to 256 | `invalid value` |

A subject that is not there or of another kind, such as a series for a `Gauge` or a number for `Bars`,
fails the page as it is built, and the log names the line, the subject and the reason. So does a
series that a label, a template or a `When` names.

### What moves by itself

Three registered widgets ([gui/widgets/](../../gui/widgets/)) move when what they are bound to changes.
At rest none has a timer or draws a frame, and in the dark or on a hidden page each is at its
end at once.

| Element | Attributes |
| --- | --- |
| [`Fade`](../../gui/widgets/fade.c) | `bind`, an integer: all it holds is seen while that is not 0. It comes in 120 ms and goes in 300 ms, keeps its place, and starts unseen |
| [`Marquee`](../../gui/widgets/marquee.c) | `bind`, a text. One that fits stands at the left. A longer one waits for `wait` ms, 2,000 by default, runs through to the left at `speed` px a second, 40 by default, with itself 48 px behind, and waits again |
| [`Picture`](../../gui/widgets/picture.c) | `name`, a picture that code gives with [`gui_picture_set()`](../../gui/include/gui/picture.h), drawn in the middle of the element; nothing without one. `scaleBind`, an integer: its size in percent, reached by a spring |

A `Marquee` has the font and the color of the element. Another text starts at its beginning, and so
does one that was out of sight. In the picture of a page at rest it stands where it is, and so it
does while [the motions are held](graphics.md) for something that is to cover the page.

The pictures have names for all pages, four in all, and are the owner's: it keeps the pixels until
it has given another picture, or none, under that name.

## Repeated rows

```xml
<List>
  <Repeat source="S:lang/index.txt">
    <Row onTap="language" data="{item.code}">
      <Label text="{item.name}"/>
      <Image src="check" style="hidden">
        <When bind="settings/locale.language" equals="{item.code}" style="shown"/>
      </Image>
    </Row>
  </Repeat>
</List>
```

`Repeat` takes only `source`, the `S:` path of a file under a resource
root, and exactly one child element, the template. It can stand wherever a
widget can, except as the root or inside another `Repeat`, and it has no
`id`.

The source is UTF-8 text without NUL bytes. Its first line is the header
`# fields:` followed by field names, each after one or more spaces. A name
is a letter followed by letters, digits and `_`, and appears once. Each
following line is one item with a tab-separated value for every field.
Lines end with LF or CRLF, and the last line may end the file. A blank line
is an error. A source has at most 64 items and 4,096 bytes; a header with no
items is valid and repeats nothing.

The resource worker stages the source as a dependency of the page (see
[resources](resources.md#staging-and-memory)). After reading the page, it
replaces the `Repeat` with one copy of the template for each item, in
source order. Every `{item.<field>}` in an attribute value becomes that
item's value, inserted as written. A value is not escaped. It can form a
translation key, a template or an `id` of its own. The reader then checks
each copy as it checks a written element, and the copies are the page's
crown targets. The GUI receives the expanded page and builds a fixed tree.
Outside a `Repeat`, `{item.` is ordinary text.

The copies count against the 256-element budget in place of the `Repeat`
and its template. Their bytes count against the plan's 65,536 bytes, added
to the page's bytes as read. A substituted value has the 2,048-byte limit
of any attribute value. Each failure fails the load:

| Failure | Diagnostic and line |
| --- | --- |
| A `Repeat` without `source`, or with any other attribute | `invalid attribute`, the `Repeat` |
| `source` that is not an `S:` path under a resource root | `invalid value`, the `Repeat` |
| No child, a second child, or a `When` as the child | `invalid element`, the `Repeat` or that child |
| A `Repeat` inside a `Repeat`, at any depth, or as the root | `invalid element`, that element |
| A source that cannot be staged | `resource unavailable`, the `Repeat` |
| A malformed source, for example one without its header | `invalid Repeat source`, the `Repeat` |
| More than 64 items or 4,096 bytes, or a page over the element or byte budget | `page limit exceeded`, the `Repeat` |
| A substituted value over 2,048 bytes | `page limit exceeded`, the element |
| A field that the source does not name, even with no items | `unknown resource`, the element |
| A copy that the reader rejects, such as an `id` that two items share | The reader's diagnostic, the element |

The source is released with the plan. When the load fails or is cancelled,
the request releases it with the document and the copies.
`tools/mksys.py --check-pages` rejects a production page if a `Repeat`
names a source that is not in the image or that the reader, built for the
host, rejects. The [font check](text-fonts.md#checks) checks each item's
text.

## Values and interactions

Use decimal pixel values for geometry. `width` and `height` also accept
`content` and percentages. A boolean is `true` or `false`. Opacity runs
from 0 to 255. Colors use six hexadecimal digits after `0x`.

- Layout uses `x`, `y`, `align`, `direction`, `gap`, `main`, `cross`,
  `trackAlign`, `padding`, `paddingX`, `paddingY`, `paddingLeft`,
  `paddingRight`, `paddingTop` and `paddingBottom`. The axis is `row` or
  `column`. `scrollable`, `snapX`, `snapY`, `onePage`, `scrollbar`, `elastic` and
  `clickable` describe interaction.
- A page is for screens of more than one size. Place what stands in the middle by `align`,
  with `x` as far from there as it is, and not by the `x` that one screen has it at. Give what goes
  from one margin to the other `width="100%"` in an element with the margins as its padding. What ends at
  the bottom edge below something has `height="100%"` in one with `paddingTop`, which has to be as high
  as the page and takes no taps (`clickable="false"`), as the list of each page of Settings does. Look at
  the page at [both sizes](../development/testing.md#the-ultra3s-screen).
- `snapY="start"`, as `snapX` does across, has a finger leave a `Scroll` that runs down at the
  beginning of one of its children, and with `onePage="true"` at the next one at most. With
  `crownSnap="item"` the crown does the same. It is for pages that are as high as the `Scroll`.
- `pressedScale` is the size of an element under a finger, in percent from 50 to 100. The element
  goes there and springs back in its drawing alone: the layout does not move. It takes the place
  of the darker look that the element would have, and a `pressedBackground` may go with it. It is for
  what takes taps, `conflicting properties` on anything else, but for a `Picker`, a `Slider` and a
  `Switch`, which show a finger themselves: `invalid attribute`.
  - An element with a background or a border has that drawn smaller. What it holds stays as large, as
    sharp and in its place. That costs what drawing the element costs.
  - One without either, a symbol alone, is drawn into a picture of its size and that is scaled. It is
    for up to 128 x 128 px. A larger one, or one for which there is no memory, gets darker instead.
- `scrollbar="off"` hides the [scroll indicator](#the-scroll-indicator), which an
  element that scrolls has by itself. The attribute takes no other value.
- `scrollable="true"` makes any element one that scrolls by design, as a `Scroll`
  and a `List` are, and `false` has no finger move it. `elastic="false"` keeps the
  content within its ends, which it otherwise goes past and
  [comes back from](input.md#how-content-moves).
- Appearance uses `opacity`, `background`, `backgroundOpacity`,
  `pressedBackground`, `checkedBackground`, `focusedBackground`, `radius`,
  `borderWidth`, `borderColor`, `checkedBorderColor`, `focusedBorderColor`, `borderOnTop`,
  `font`, `textStyle`, `textColor`, `checkedTextColor`, `disabledTextColor`,
  `focusedTextColor`, `letterSpacing`, `lineSpacing` and `textAlign`. The
  `focused` colors paint the page's active crown target.
- An element that takes taps shows a finger on it. `pressedBackground` is its color then. One
  that has none, of its own or by a `Style`, is darkened by 40 percent with all it holds, a
  `Button` as the theme has it. Taps go to a `Button`, a `NavigationRow`, a `Switch`, an element
  with an action, `page` or `close="true"`, and one with `clickable="true"`. A `Picker` and a
  `Slider`, which take a finger, too, show themselves what it does to them. An element that covers more than half of the screen is
  a page or its ground and shows nothing. A finger that moves on past the tap distance
  [taps nothing](graphics.md#drags-and-presses), and the look goes.
- An element that takes taps is a [target](graphics.md#targets). A tap up to 2 mm beside one,
  where nothing else takes it, is for it. So `padding` around it, or an element of its own that is
  larger than what it shows, is not needed for the finger's sake. Give a target the size and the
  room beside it that let a finger get it on 72 px, 6 mm, each way. An element without taps inside
  a target leaves them to it and needs no `clickable="false"`. Outside of it a title, a text or an
  entry without taps keeps those on it, and those nearer to it than to the target, but for a sign
  close beside or below the target. So put a text that belongs to a target into it.
- A `Picker` has either `options` or `min` and `max`, from -9,999 to
  32,767 and at most 128 values apart. A range `Picker` formats each value
  with `format`, `%d` by default, and takes `maxBind`, an integer subject
  that lowers its upper limit at run time. `wrap="true"` makes either kind
  cyclic. `selected` and `bind` are an index for `options` and a value for a
  range. See [crown input](input.md#picker-ranges-and-wrapping).
- A `Picker` with `crown="true"` takes `caption`, text as a label's `text`
  accepts it, shown below its value while the crown turns another target; its
  other options show only while it is the target. `captionTextStyle` and
  `captionTextColor` style the caption, and `optionTextStyle` and
  `optionTextColor` the options around the selected one, on any `Picker`.
  Each defaults to the `Picker`'s own text style or color. See [captions and
  neighbouring options](input.md#captions-and-neighbouring-options).
- A `Scroll`, a `Picker` or a `Slider` with `crown="true"` is a crown target of its page.
  `crownDefault` marks the target that is active when the page opens, and a
  `Scroll` also takes `crownStep`, in pixels per detent, or `crownSnap`,
  `none` or `item`, but not both a step and an item snap. `crownHaptic`,
  `detent` or `none`, controls haptic feedback, and `crownHapticEvery`, from 1
  to 16, sets the detent interval when feedback is `detent`. A page with
  several targets marks exactly one default. A component included with
  `Use` declares none. See [crown input](input.md#page-declaration) for the
  diagnostics and for how a turn moves a target.
- A label has either `text` or a `bind` to an integer or text field, an
  integer's with an optional `format`.
  `text` accepts literal text, a translation such as `@time.hm` or a Janus
  template such as `{face/clock.second:02}`. A format accepts one decimal
  conversion such as `%d` or `%02d`. Escape literal percent signs as `%%`.
  Resolve a subject in the owning component before searching global topics.
- Every label's text, literal, translated, templated or bound, takes the
  same [text path](graphics.md#text). Emoji sequences show as one
  character each, a placeholder until an emoji font exists, and invisible
  formatting characters are removed. A wrapping label with CJK, Hangul or
  emoji breaks its lines by one rule for all of them: closing punctuation
  never starts a line, opening punctuation never ends one, `——` and `……`
  stay together, Han and Kana break between characters, Hangul and Latin at
  spaces. Other text wraps as the renderer always wrapped it.
- A button can name an application action through `onTap`, `onPress`,
  `onRelease` or `onHold`. The optional `data` string travels with the
  event. A switch, a picker or a slider can also emit `onChange` with its decimal
  value in the event payload: a switch's state, an `options` picker's
  index, a slider's or a range picker's signed value. This needs space for at least six bytes.
  The application event channel determines the recipient. A `page`
  target requests navigation in the owning application. The window manager
  decides whether the destination exists and can be opened.
- `close="true"` on a `Button`, `Row` or `NavigationRow` closes the page
  that contains the control when it is tapped, after the tap's action
  events are published. The window manager closes it with the edge swipe's
  slide. On a page that is not above another page, it does nothing and
  logs once, as [system surfaces](system-surfaces.md#close-a-page)
  describes. A `Row` with `close="true"` takes taps as one with an action
  does. `close` on any other element fails the page with `invalid
  attribute`, and `close` with `page` on one control, whatever its value,
  with `conflicting properties`, each at the line of that element. A
  `NavigationRow` needs `page` or `close="true"`.

### The scroll indicator

Every element that scrolls by design shows where its content is while it moves. A
page writes nothing for it, and an application installed later has it, too.
[`gui/loader/indicator.c`](../../gui/loader/indicator.c) has its look in one place,
to be judged on the watch:

- **The track** is the same for the whole system, whatever the page: 76 px long and
  6 px wide, white at 12 percent, 10 px from the right edge of the screen, its
  middle a third of the way down, beside the crown and clear of the clock in a title
  bar. For content that runs across it lies along the bottom edge, in the middle. In
  an element that does not reach there it is as near to that place as it gets within
  the element, and as long as the element if that is shorter.
- **The thumb**, white at 60 percent, is as long to the track as what shows of the
  content is to all of it, 12 px at least, and as far along it as the content is
  scrolled. [Past an end](input.md#how-content-moves) it stays at that end and gets
  shorter with the way, down to 6 px where the content can go no farther.
- **It shows** for 1.2 s once the page is first drawn with more content than fits,
  and again as the content moves, by a finger, the crown or otherwise, until it has
  rested for 0.9 s. It fades in 0.25 s. Content that comes to fit, the screen going
  off and the page closing end it.
- **Of several** elements on a page only the one that moves shows it. As the page
  opens that is the outermost.

LVGL's own scroll bar is off in every page. Its track is as long as its element, so
that it would lie elsewhere on each page, and it shows either for good or only under
a finger, never for the crown.

An element that scrolls only because LVGL lets every object, such as a `Container`
with a child that goes past it, shows nothing. `scrollable="true"` makes it one that
scrolls by design. `scrollbar="off"` hides the indicator where the page shows by other
means where it is, as the dots under the watch faces do.

## Limits

Each source and its retained plan have separate 65,536 byte limits.
Allow at most 16 levels including the root, 256 elements including
declarations and the copies of a `Repeat`, 48 attributes per element and
2,048 UTF-8 bytes per attribute value. A `Repeat` source holds at most 64
items and 4,096 bytes. A page declares at most eight crown targets. Decimal
dimensions run from 0 to 4,096 pixels or 0 to 100 percent. Positions and
spacing allow a sign. Font sizes run from 1 to 256 pixels. The runtime ABI
sets event name and payload limits.

The [source reader](../../gui/loader/source/) uses Expat with a private
allocator. The parser, decoded plan and dependencies share the staging
budget. A failed request retains its diagnostic until the owner releases
or replaces it. Read it on the GUI thread with `gui_preload_error`.

## Ownership and errors

The [view builder](../../gui/loader/view.c) prepares one font face or named
style per turn, every face before any style. Each font's view takes a turn
of its own after its last face. The builder then builds groups
of at most three page elements.
Style bindings and layout are attached to the same tree. A cancelled
builder deletes its hidden root, which also releases widget observers.
The [plan](../../gui/loader/plan.c) retains the source, styles and its
references to shared font views until the owner drops the scope after the
last instance. See [graphics](graphics.md#fonts).

The resource worker reads and validates a bounded document, resolves file
dependencies and the page's fonts, then hands immutable, typed data to the
GUI. Only the GUI thread creates objects, installs observers and attaches
actions. Pending work is private until construction succeeds. Replacing the
request or destroying its owner cancels work and releases staged data after
the last reader. The last complete view survives a failed replacement.

Unknown elements and attributes, conflicting values, invalid references,
malformed XML and exceeded budgets fail the load. A valid retry on the
same path must work. Test both a changed override and an absent override.
Verify behavior with the real package and with the QEMU page fixtures.
