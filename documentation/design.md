# Layout Paint: design

This is the design of the painter, as it has been decided. A section says what is built and what is not; nothing here
promises a date.

## 1. What the library is

A library of one object, a painter (`GLAYPAINT_Painter`), made once with an options record and used for many frames.
`glaypaint_paint()` takes a layout context, a layout result, the environment the layout was run with (scroll state and
device pixel ratio) and a `GSHSCENE_Store`, and returns a closed `GSHSCENE_List` plus a report: the refusals (a property
or value not drawn yet, by the property ledger's name and the slice that builds it), the diagnostics (a clamp, a
hint-less glyph, an approximation with its bound) and the limits it met. The strict form fails on the first refusal, as
layout's does.

A list and not a retained scene: identical content interns to one handle in the store, so an unchanged subtree costs a
lookup and a repaint after a small change reuses what did not change without a second representation. The library
opens no window, links no GPU library and no sink.

The options hold what the caller owns and the library must not fetch: the content table (section 8), fonts, the system
color palette, the highlight ranges, the widget painter, the paint-worklet seam (refused), and the limits.

**Built:** the painter object, its options, its limits (section 10), its report, the gates and the pixel harness (section 11),
and the lowering (section 12 on): the canvas, backgrounds, borders and border images, outlines and shadows, images, clips and
masks, scrolling and transforms in two and three dimensions, groups with opacity, blending and filters, text with its
decorations, emphasis marks, shadows and highlights, web and color fonts, initial letters, the borders of tables, gap
decorations and formulas. **Not built** is refused by name, with the slice that will build it (the table of
section 7), and the strict form fails on it, so the interface cannot be mistaken for a painter that drew nothing correctly.

## 2. Dependencies

The library reads computed values from `markup` (`GMARK_CSS_Computed_Style`, which layout hands over opaquely; names are
markup's and are never re-spelled), draws glyph runs from `layout-inline`'s line types and `font`, builds paths with
`shape-geometry`, takes colors from `color`, decodes nothing (the caller decodes, section 8) but converts pixels with
`image`, lowers SVG content and the `url()` effects of a box with `vector`, and takes trigonometry and powers from `math`: `libm` is forbidden (section 9).
`shape-cpu` is a dependency of the tests, tools and examples only. `check-edges` holds every `#include` and every linked
shared object to the manifest.

## 3. Units, snapping and the coordinate chain

Layout speaks 1/64 px; the scene speaks doubles. A layout length becomes a double exactly (a multiple of 1/64). The list the
painter writes is in **device pixels**, as layout's lengths are, and the painter must round edges to whole ones, so the target's map is the
identity. What a style says is in CSS px, and is multiplied by the element's zoom and the layout's device pixel ratio once, where it is
read (`glaypaint__used_zoom()`, `src/scale.h`).

What a browser snaps was measured in both pinned browsers (`tools/pixels/PROBES.md`), and the painter follows it, in
one place: every box edge, border edge and image destination edge is rounded to the nearest device pixel, a half up; the
used border width is drawn as computed (computed `border-width` is already floored to whole device pixels, and layout's
geometry is never snapped: it compares exactly); a text baseline is rounded to a whole device pixel and the pen's
horizontal position is not. The content edge is put on the pixel it rounds to as laid out, from layout's own used padding, so a
percentage is resolved and a zoom is counted once. These are used-value rules and live here, never in layout.

## 4. Color

Every computed form of a color is drawn: markup gives its numbers (`lab()`, `oklch()`, `color()` in every predefined space,
`color-mix()`, relative colors, `light-dark()` of the element's used scheme, `currentcolor`, system colors of the style's
environment), and the painter converts them to sRGB coordinates, mapped into the target's gamut by CSS Color 4's "CSS Gamut Mapping".
Neither pinned browser gamut maps (both clip per channel), so out-of-gamut cases are rulings against the text. A color written as sRGB
in the old syntax keeps its bytes. `device-cmyk()` is converted by CSS Color 5's naive conversion (there is no `@color-profile` for it
here; neither pinned browser implements the function). `color()` in a custom space has no numbers without a caller's profile and is
refused (5.7.1).

**Custom color spaces.** `color(--name ...)` asks `GLAYPAINT_Platform::color_profile` for its sRGB value; a space the caller does not
know is an invalid color, painted as transparent black (css-color-5, "custom-color"). Inside `color-mix()` or a relative color it is
not resolved, and is refused `color-space` (5.7.1).

**The target.** `GLAYPAINT_Options::target_space` is sRGB (the default), Display P3 or BT.2020. Colors are held in sRGB coordinates in
all three; for a wider target one outside sRGB keeps components below 0 or above 1 and every paint names sRGB as its space, so the
sink converts to the surface's. A solid paint or stop outside sRGB is given in linear sRGB, so no sink has to choose how the sRGB curve
continues below zero. A translucent color composites as `shape-scene` states: to nearest, where the browsers truncate, one
level at some alphas (`alpha-rounding-sweep`).

**Images.** An untagged raster is sRGB. A `gAMA` alone within a twentieth of 0.45455 is
sRGB too. A tagged one (ICC profile, `cICP`, `cHRM`, another `gAMA`) is converted by `image`'s color transform
to the target's space, relative colorimetric, before it reaches the scene, which carries no profile; for a wider target a space the
scene names (Display P3, BT.2020, A98) is carried to the sink instead. `image`'s converted integer samples are clipped, as both
browsers clip.

**Gradients.** A line the scene can interpolate (sRGB, linear sRGB, Display P3, A98, BT.2020, with every color in sRGB's gamut) is
recorded as its stops. Any other (a space the scene lacks, a hue method, colors in the newer syntax with no `in`, which interpolate
in Oklab, colors outside sRGB, a component of `none`, a hint in a named space) is sampled: each segment is halved until a straight line between neighbors is
within half a level of `color-mix()`'s own interpolation, each sample mapped into the target's gamut after interpolating, and the
report notes the approximation.

**`font-palette`.** `palette-mix()` mixes the palettes entry by entry by the rules of `color-mix()`; an `override-colors` color in any
space is converted like every other.

## 5. 3D rendering contexts

The scene's maps are affine, so `perspective` and `preserve-3d` cannot be expressed in them. Layout hands each item's
matrix; the painter does the geometry (depth sort and splitting of the planes of one rendering context, as CSS
Transforms 2 requires and Chromium does) and draws each convex piece through the scene's planar projective item
(`gshscene_list_projective`). `src/plane.c` is the geometry and `src/lower.c` the use of it.

* **Planes.** A transform node that does not flatten (its parent preserves 3D, or it is under a perspective), the transform node of the
  root of a rendering context, and a node whose matrix is not an affine map of the plane are *planes*. What is drawn under a plane
  goes to a scene list of its own, which becomes a picture when the plane is complete (at the end of the box that owns it: the root
  of its context, or the plane's own box). The root of a context that has no transform of its own has a plane that is its own.
  Everything under a node that does flatten is drawn as before, through the affine map of the chain to the nearest plane, so a
  chain of 2D transforms stays six numbers.
* **Painting order.** Coplanar planes are drawn in painting order, so what a plane draws after another plane of its context was begun
  goes in a further plane at the same place, and is over it. A scene group that is open in a plane keeps its content together.
* **A plane no perspective bends.** A plane that is whole (nothing cuts it) and whose homography is affine is drawn as an instance of
  its picture through that map, so its edges are the ones a 2D transform gives, and not those of a sampled picture.
* **Placing a plane.** The plane's matrix into the space its context is seen in is the product of the chain from the node that
  flattens (the context's root, or the viewport), taken with the node's own depth. A plane is hidden when its box has
  `backface-visibility: hidden` and that matrix turns its back to the viewer (the sign of the plane's normal through the inverse,
  as in section 17). What of it can be seen is its ink (the extent of what is drawn in it, widened by the box and text shadows,
  the outline and half a line's height of a line of text; a filter's reach, a border image's outset; unbounded for the rules in a container's gaps), cut to the
  half-space in front of the viewer and to the viewport. The picture is made at the scale the screen draws the plane at where it
  draws it largest (a multiple of 1/64, at least 2 for the picture to be sampled finely, at most 8, and no more than the render
  holds), and is magnified with the linear filter and minified with the area filter.
  A context nested in a plane adds to the plane's ink what its own planes cover. A plane that goes far from the viewer, to its
  horizon perhaps, has no one scale at which the render holds a picture of it: it is drawn in bands, each twice as deep at its far
  edge as at its near one and with a picture at a scale of its own, from the far one on, each reaching a pixel under the next as pieces do (below).
  What a picture holds goes past what is shown of it by the reach of the plane's filters, which read it.
* **Ordering.** The planes of a context are sorted back to front by a binary space partition: the first plane in paint order is the
  root, planes behind it are drawn first, then the planes in its surface in paint order, then those in front. A plane that
  straddles another's plane is cut along the line where they meet (CSS Transforms 2: intersecting elements "are rendered with
  intersection", which Firefox does not do and Chromium does). Planes that do not share any area of the screen are not ordered, and
  so are not cut: an order between them would show nothing but a seam where a cut is drawn. The pieces are limited by
  `limits.max_planes` (4096); past it a plane that would be cut is drawn whole on the side of most of it and a note is reported.
  Two pieces of one plane that meet have smooth edges there, through which what is behind the plane would show, so the one drawn
  first goes a pixel under the other. Where a color or a group in the plane is translucent they only meet: the pixel would be drawn twice.
* **A root with no transform.** Layout gives a box whose used `transform-style` is `preserve-3d` an identity transform node when
  its parent has a `perspective`, or when it begins a context under a chain that does not flatten, so that it is a plane like any
  other.
* **Limits of the model.** `background-clip: text` is drawn only from what is in the same plane as the box.

## 6. Where the browsers split

The standing rule: the pinned specification text; otherwise what both pinned browsers show; where they differ and the
text does not decide, a row of `tools/pixels/rulings.tsv` names the case, the reference followed (Chromium by default),
the class applied to it, the evidence and the reason. A ruling is never silent: a recording pair that differs beyond
the envelope and has no ruling is a case that is not counted as correct.

Two splits are measured and kept: Chromium dithers a smooth gradient and Firefox does not, which leaves the two within one
level and our pixels within it too; and a raster scaled by a non-integer factor is filtered by each engine with its own
arithmetic, which the two browsers share and the scene's filter does not (the largest difference is in
`tools/pixels/MEASURED-RENDER.tsv`). The second is the class `FILTER`, a ruling that holds our pixels to a delta of the
measured size even when the recordings are bit-identical; a case that does not need a filter uses `image-rendering:
pixelated` and is exact. Where the browsers part in drawing a color hint, the case is `ANALYTIC`, with a
page of the curve's own colors as its reference.

## 7. The drawn-state table

Layout's property ledger says which properties are painted; this library keeps a table of its own, one row per property
with a painting share, each `drawn` or `refused (slice)`. A gate fails when the ledger has an entry the table lacks, when a
row says `drawn` and no pixel case or test names it, and (at exit) when a row is `refused`. The painter reports a property
it does not draw, by name, from the same table.

A kind of paint item that the walk of the list does not know is an internal error, and a test fails when layout has a new one, so that none can be passed over.

**The box of a page** (`draw_page_background()`, `draw_page_borders()`). The background covers the page and what of its bleed the sheet has room for, whatever
`background-clip` says. Its layers lie in the page's padding area or the one `background-origin` names, and those with `background-attachment: fixed` against the
whole page (CSS Paged Media 3, "Page Backgrounds and Painting Order"). The canvas comes over it and ends with the border box, whose round corners it
has (`draw_page_canvas()`): all of it at once, before the root element's group, and its layers with `background-attachment: fixed` lie against the page area. The page's borders and its outline are over the canvas, under all the contents. Properties that CSS 2 does not have are undefined on a page: those that
Chromium applies are drawn (`border-radius`, `corner-shape`, the newer background properties, `outline-offset`), and `box-shadow` and `border-image`, which it
does not apply, are not. Firefox draws nothing of a page's box.

What a page is on may be larger than the page (`GLAY_PageSheet`). Then all of the page is clipped to its bleed area, and the marks are drawn outside it
(`draw_page_marks()`): crop marks are 24px long lines that extend the edges of the page box, a cross is as large and is in the middle of each side. The text says what they
are for and not how they look; the sizes are this library's. They begin 4px past the bleed area and the page box, and are cut or made smaller where the sheet ends.
`page-orientation` turns a page "after the page has been laid out", for display: that is for who shows it (`GLAY_Page::rotation`).

What a formula draws besides its text (`src/math.c`) takes the `color` and the `visibility` of its element and nothing else that text
takes: MathML Core paints a fraction bar, a radical and a stretched operator "with the color" of the element. A bar is snapped to
device pixels as a line is, along the line or across it, and a sign is drawn from its unhinted outlines as one run of glyphs. Layout has
placed them all.

The strokes of a `menclose`, which layout lays out for a caller that asks for it, are the same items and two kinds more. A straight stroke is
the rectangle it covers, its ends cut square, where layout has it. A round one is the ring between two rounded rectangles or two
ellipses. One with straight sides has them where bars there would be, so that a box is as sharp as its four sides and as large; an ellipse is
not snapped. A bar that ends at the edge of another ends where that edge is drawn, whatever each is rounded to, so that sides that meet in
layout meet on the page.

All the items of an element are one drawing. In a color that is not opaque they are drawn opaque in a group with the color's alpha,
so that the page shows through as much where two strokes cross, or a root's sign meets its bar, as anywhere else on them.

## 8. Content from the caller

Layout never decodes. The painter asks the caller, per replaced element and per CSS image, for what to draw through a
content table in its options: a decoded raster, a vector document, an already lowered scene picture (a canvas, a video
frame, another painter's output), a nested layout (an `iframe`), or a widget (a form control, drawn by the toolkit's
callback, which gets the used `accent-color`, `color-scheme` and `appearance`). It is asked, too, for the element an
identifier names, which is where a `url(#id)` effect starts. A missing answer is a diagnostic and an
empty replaced box, never a guess.

## 9. Determinism

`shape-cpu` is bit-identical on every host, so the painter's list and render hashes are goldens that must be the same
on x86-64, i686, aarch64, s390x and win64. No float-dependent decision may read an unfused or host-dependent result: every
compile-flag set names `-ffp-contract=off` (`check-fp-contract`), no x87 instruction is in an x86 object
(`check-no-x87`), and no `libm` function is referenced or defined, with no exemption (`check-libm`). `check-gates` runs
each of them on its planted violation and on a clean control at every `make test`, so a gate that measures nothing
fails.

## 10. Limits

`GLAYPAINT_Limits` bounds what a hostile page can make large: nesting depth, items, groups, filter and mask nesting,
picture and image bytes, glyph runs and the planes of a 3D context. A field of 0 is its default; a value above its
hard maximum is `GLAYPAINT_ERR_INVALID`, naming the field. The walker is iterative on an explicit stack, so depth is a
limit and not a stack overflow.

How each is held:

| field | where | past it |
| --- | --- | --- |
| `max_depth`, `max_items` | the walk, as each frame or item is made | `GLAYPAINT_ERR_LIMIT` |
| `max_mask_depth` | the walk (clip paths) and the finished list (masks) | `GLAYPAINT_ERR_LIMIT` |
| `max_groups`, `max_glyph_runs`, `max_filter_depth`, `max_picture_bytes` | the finished list with the pictures it draws | `GLAYPAINT_ERR_LIMIT`, no list |
| `max_image_bytes` | the caller's raster, before anything is copied from it | `GLAYPAINT_ERR_LIMIT` |
| `max_planes` | the sort of a 3D context | a note; the last planes are drawn whole |
| the step limit of a filter list (section 16) | reading the list | `GLAYPAINT_ERR_LIMIT` |

Those checked over the finished list count what was made, so the walk that made it is bounded by `max_items` and `max_depth`.
Clip paths and masks are each counted against `max_mask_depth` and not against each other. `make check-page` holds every
field and the step limit at its bound, fails the painter's allocations in turn, repaints changed pages, and paints
in a locale with a decimal comma.

**Far things.** Pages hide what they do not want seen with `left: -99999999999px`, and give boxes heights of a billion pixels. Layout holds
a length to 2^25 px, but a sink's coordinate is 26.6 in 32 bits, and `shape-cpu` refuses an item with a coordinate past 2^24 pixels
wherever the rest of it is. So the finished list is brought within 2^23 device pixels of its origin (`far.c`). An item wholly past
that is left out, a glyph run loses its glyphs that are, and a clip that is becomes an empty one. An outline that crosses the limit has its points
moved to the nearest point within it, when that changes nothing inside: when each segment that crosses is a line along an axis, and every other is
wholly inside or wholly past one side. Paints keep their own coordinates, so a gradient is unmoved. What is left as it is, and which the sink
refuses by name (`resource-limit`), is a slanted or curved edge that crosses, a stroke that does (its dashes are reckoned along all of it),
what a filter could bring back (one that moves things by 2^22 pixels, or tiles), and what crosses inside a picture or a 3D plane.
`make check-page` holds pages with such lengths to the pixels of the same pages with ordinary ones.

**Hostile input.** `tests/fuzz/fuzz_paint.c` takes an HTML page through style, layout, painting under small limits and
rendering; a painting that fails with anything but a limit, a refusal or out of memory, or that differs from a second one, is a
finding. `make fuzz` runs it (clang), and `make fuzz-replay`, part of `make test`, replays the committed seeds in an ordinary
build after seeing a planted replay fail.

## 11. The pixel gate

The corpus is `tools/pixels/cases/<name>.html`, one page per case, written from a section of a pinned specification
(the case names it, and the checker resolves it against the pinned text). A case declares its viewport (default 200 by
200 CSS px), its device pixel ratio (default 1), its scroll state and its oracle. The only fonts are the pinned ones.

**Recording.** `tools/pixels/record.py` runs the pinned browser image with no network, drives each browser through
WebDriver BiDi and photographs the viewport of each case twice; a case whose two recordings differ is refused. The
recordings are committed under `tools/pixels/recorded/` with a manifest of hashes, and `make test` reads them: it never
starts a browser.

**Determinism.** The painter makes the same list and shape-cpu the same pixels on every host: `tools/pixels/GOLDENS.tsv` holds, per
case, the content hash of the list (interned as a picture) and a hash of the raster, and `make test` fails on a hash that moved,
a case with no row and a row with no case. `check.py score --write-goldens` rewrites the table after a change that is meant to move it.

**Ours.** `tools/pixels/render.c` (with `page.h`, which the other whole-stack harnesses share) builds the same page through markup, layout, the painter and shape-cpu into a
raster; `tools/pixels/compare.c` decodes recordings with the image library, the gate's only reader of PNG, and compares.

**Classes.** A case's class is computed from the two recordings, never chosen: `EXACT` when the browsers are bit-identical
(ours must be too), `ENVELOPE` when they differ within the bound `TOLERANCE` gives (each of our pixels must lie in the
two browsers' range, widened by the tolerance), `TEXTINK` for a real typeface (the ink marks and their coverage mass),
`FILTER` for a raster resampled by a factor that is not whole (section 6), `SPLIT` where a ruling names the reference, and
`ANALYTIC` where no browser draws it and an independent reference does.
The tolerances are measured, and `make check-pixels` shows that each planted perturbation of a correct picture (a shift,
a fade, a hue rotation, a grown edge, a transposition, a blank, a wrong size) is refused by the class that should refuse
it.

A blank picture fails unless the case declares it, a missing recording, a skipped case or a failing renderer is a
failure and not a skip, and a case the painter refuses (by name) cannot pass: `make pixel-score` reports each.

## 12. What the first lowering draws

The painter reads layout's paint list item by item (a stacking context, a container, a canvas, a box's decorations, its
content, a line of text, the outlines of a group) and writes closed shapes to the scene list in that order. It never
reorders: stacking is layout's, tested there.

* **The chain.** Each node of the list's chain (scroll, clip, transform, sticky) has an affine map in device pixels; a
  clip node is a rectangle rounded by the padding edge's radii (the border radii less the border widths); a switch from one
  node to another pops and pushes the clips of the two chains down to their common ancestor. A transform node is a map of the
  plane (section 17), or a plane of a 3D rendering context (section 5). Scrolling, sticky and anchor nodes are maps too
  (section 14).
* **The canvas.** The root's background color paints the canvas; a root with none and no image hands it to the `body`
  (CSS Backgrounds 3, 2.11.2), which then paints no background of its own. The canvas covers the viewport.
* **Colors.** A computed color is converted once, to the way a browser holds it: an alpha rounded to a byte, and each channel
  multiplied by it and rounded to a byte, given back to the scene as a straight color. This is why a translucent fill agrees
  with both browsers to the level; the scene's own blend rounds to nearest, where Skia's truncates, and where they differ
  by one level (an alpha such as 0.35 over some colors) only the case that measures it puts one (`alpha-rounding-sweep`,
  section 4).
* **Backgrounds.** The color is filled in the shape `background-clip` names (border, padding or content box, rounded by the
  radii for that edge; `border-area` is the border itself drawn in the background's color as one shape, so the gap of a
  double border, the holes of dots and dashes and a hidden side are not painted, and a translucent color shows once where
  dots overlap). `background-clip: text` is the text's geometry (section 13.4).
* **Borders.** Four sides of one solid or double style and color are one ring (an even-odd fill of the border edge and the
  padding edge), so no seam is left at a corner. Otherwise each run of adjacent sides alike in style and tone is clipped to
  the polygon that runs from the outer corners through the inner corners, extended to the middle of the box so that a
  rounded corner's material is covered, and the ring is filled in it. Where the neighbor has no width
  (as with the style `none` or `hidden`) the side takes the whole corner, and all of the curve of a round one, which thins
  out to nothing along the neighbor's edge however far it reaches; a neighbor with a width and a style in a transparent
  color still takes its half (the classic border triangle). Where two runs meet, both cut along the slanted line, what is
  behind the border would show through the pixels the line crosses. As in Chromium (`tools/pixels/PROBES.md`, section 5) the
  runs are drawn in an order, `side_under()`: the more transparent first, then the styles with gaps (`double`, `dotted`,
  `dashed`), the shaded ones and `solid`, then the top and bottom before the left and right. A side with square corners under one without gaps is not cut
  there but covered, so the pixel is the mean of the two colors; at a round corner, or between two styles with gaps, both are
  cut, and so is a groove, ridge or double side anywhere in a border with a round corner.
  Translucent sides that meet are drawn opaque relative to one another inside nested groups, one for each alpha, so that the
  same holds for them (`draw_border_runs()`). A double border is three parts, `floor((w + 1) / 3)` each, and
  solid under 3 device pixels; groove, ridge, inset and outset use Chromium's darkening and lightening of the color (the
  pinned browsers split here, `tools/pixels/rulings.tsv`). The two bands of a groove or ridge are whole device pixels
  (`outer_band()`), and where the width is odd the browsers split again: the painter gives the extra pixel to the band
  Chromium does, the upper or left one of a side of a square border, the inner one of a border with a round corner
  (Firefox: always the outer). In a border with a round corner the outer band's tone fills the whole width and the inner band
  is drawn over it, so that nothing shows through between them along the curve. A side of one device pixel is drawn in the border's own color, as in both. `dotted` and `dashed` follow Chromium's layout
  (`src/dash.c`; `tools/pixels/PROBES.md`, section 10): a dash is `3w` under a gap of `2w` for a width under 3 device
  pixels and `2w` under `w` from 3 up, the gap changed so that whole dashes fill the side, a side no longer than two
  dashes is solid, and one with no room for a whole gap has two dashes and a gap shorter in proportion; a dot is a disc as wide as the border,
  centered half a width from each end, and up to 3 pixels a square on whole pixels (`glaypaint__dash_square_dot()`); two sides alike in style and color run to the corner and its dot or dash is drawn twice; a
  border with a radius is one closed line down its middle, laid out as a whole whatever the colors of the sides are, and
  clipped to each side's wedge. The line is measured as Chromium measures it (`closed_line()`: half of each side's width in from the
  edge in whole pixels, its curves along chords), since a pixel decides between two counts of dashes. Each side has the
  pattern of its own width along it, cut to the border's band; a side is a line of its own where the border's inner edge is square at both of its ends
  (`line_curved()`), which it is at a square corner and at one whose radii are not more than the border is wide, and the outer curve cuts it. The marks
  agree with Firefox only along a straight side, so these cases are `TEXTINK` against Chromium.
* **Radii.** Eight radii from the longhands (physical or logical), percentages of the border box as laid out (not as snapped to device pixels), and the scaling of
  CSS Backgrounds 3, 5.5 when curves would overlap.
* **Partial borders.** `border-limit` and `border-*-clip` (CSS Borders 4, "not ready for implementation", read here from its
  own examples) are drawn by cutting the border: a run of sides alike in style and color is one path, the union of the
  wedges of its sides cut to the stretches that stay. A stretch is measured along the whole side of the border box from its
  left or top end; a corner area is the radius box; a length reaches into the side from the edge of the corner area, a
  percentage from the corner of the border box. Dots and dashes are cut by the same clip, not re-laid out to end on a whole
  dot, so a dotted border limited to `sides` has a cut dot at each end. The pinned browsers draw neither property, so each
  case is a page that draws the whole border and masks what the property leaves out.
* **`border-boundary`.** With `parent` an element's border is drawn once more along the padding edge of its parent, inward from
  it, and cut to the element's padding box: where the element crosses the edge, or a round corner of the parent cuts it, there is
  a line, and where the two edges meet its own border is that line. The draft (CSS Round Display 1, 5) says only that such borders
  "could be drawn". The parent is that of the box tree, less boxes of no element; one that is broken has an edge for each piece.
  Both boxes are where layout and scrolling put them, before the transforms, which move the lines with the element. An element
  whose border is an image, or follows a `border-shape`, has no such lines. `display` asks for the same along the edge of the
  display. The painter takes that for a rectangle that holds the viewport, which nothing drawn crosses, so it draws nothing.
* **Corner shapes.** `corner-*-shape` (every superellipse parameter: `round`, `bevel`, `scoop`, `notch`, `square`,
  `squircle`, `superellipse(K)`) makes the outline of a box from the border contour path of CSS Borders 4: each corner is cut
  from the box its radii were measured in, the edge of a border or of the padding box is that box inset, and the corner
  follows the original shape moved in along its normals by the widths (src/contour.c), clipped to the inset box. Curves are
  flattened to 1/256 pixel. An edge grown outward (an outline, a shadow's spread) takes the same path: the corner's curve is
  offset outward and its ends run on along their tangents to the new edges, and two ends of a concave corner that cross meet
  where they do. The draft adjusts the radius of every corner shape for an outset, as a shadow's radius is adjusted; here
  that is done for `round` corners alone, as Chromium does and the draft's web-platform-tests references are drawn. Concave corners also scale the radii so that two opposite ones do not overlap (the hull test of
  the draft). Backgrounds, borders (`solid` and `double`), outlines and the overflow clip follow it. Dots and dashes
  are laid along the contour down the middle of the border; a dashed contour starts with a gap, has dashes half a pixel
  longer than a straight side's and is stroked at 2.2 times the width, and the stroke is cut to the border's area (fitted to
  Chromium, PROBES section 10). Partial borders cut a shaped box exactly as a round one: the corner areas are the radii's
  (`border-limit`, "as defined by the border radii") and the parts are measured along the side.
  `background-clip: border-area` takes the shaped border too, and cuts an image layer to it as `text` cuts to the glyphs.
* **Outlines.** An outline is queued when its box's decorations are drawn and painted when the group's outlines item
  comes, after the group's content, as one uniform border around the border edge grown by the offset and the width, its
  radii grown with it.
  That of a table with captions goes round these too, which layout has an item for (`GLAY_PAINT_TABLE_OUTLINE`).
  A large negative offset leaves its outside at twice the width, in each dimension on its own.
  `outline-style: auto` is Chromium's focus ring (`tools/pixels/PROBES.md`, section 11): two CSS pixels wide whatever
  `outline-width` says, straddling the border edge (pulled inside by a border, by 1 pixel or the thinnest border), with a
  white band under its outer half, and the corners the box's radii at the middle of the ring or 3 pixels where the box has
  none.
* **`box-decoration-break`.** A box with more than one decorations item is `slice` (the sides at a cut have no border and
  the corners at it are square) or `clone` (each piece is a whole box). Under `slice` the background's positioning area is the
  unbroken box: its border box is this piece's, moved back by the inline extents of the pieces before it and as long as
  all of them together, and its clip is the piece's own.
  The parts of an inline box that a block broke are boxes of their own in layout and pieces of one box here: an inline box's
  pieces are found by its element (`piece_key()`).
* **What is shown over again.** A table header or footer that a later column or page repeats is the same fragments in another place,
  so the paint list has items of one box and one line for each place, and `GLAY_PaintItem::copy` says which. Items of another copy
  are not more pieces of a box that was cut, nor more runs of a line: each copy is drawn whole.
* **A box that a column or a page divides** (CSS Fragmentation 3, 5.4). `glay_fragment_index_*` says of each fragment how much of its box
  is before it and how long the whole is. Under `slice` the decorations are those of the undivided box - its corners, its dashes, its
  layers, its border image, its shadows - and a clip open at the sides that are not cut leaves this fragment's part of them. The widths
  and the paddings of a side that is cut are those of the fragment that has the side. Tiles that no part of the fragment shows are not
  made. Under `clone` each fragment is a box of its own. The corners an `overflow: clip` box cuts its contents to go the same way: the
  undivided box's edge, cut again to the fragment. A row or a row group has the same, and shows its background in the pieces of its cells.
  Of a box that has ended, whose later fragments are there only for what overflows it, only the outline is drawn,
  which goes round each fragment.
  Each page is a layout of its own, which does not say how long a box is that goes on. So a caller lays out all pages and names them
  (`glaypaint_painter_set_pages()`) before it paints the first; of an inline box the pieces on the pages before are counted there too. A
  page that goes on to others and was not named is an error of the caller, and not drawn as if its boxes ended there.
  A caller that does not hold all pages lays them twice (`glaypaint_painter_record_page()`, then `glaypaint_painter_give_page()`).
  The painter keeps layout's page ledger, the pieces of each box on each page, only of boxes that are on more than one page, and copies
  without children of their first and last fragments. A page of the second pass is compared with the ledger and its pieces with those
  counted, and a painting that lacks a page it needs is refused by the page's number. The pictures are those of the first way, which
  `check-released` holds them to, byte for byte.
  The layers on the canvas lie against the undivided root in the same way, and cover each page beyond the root's part on it.
* **Masks, clips and filters of a box in fragments.** The paint list has a group for each fragment of a box that has one of these, and for
  each copy of it, since "graphical effects ... are applied per fragment" (CSS Fragmentation 3, 5.5). Under `slice` a `mask`, a `clip-path`,
  a `clip` and the edge of a `backdrop-filter` are those of the undivided box, of which the fragment shows its part, and under `clone` the
  fragment's own; a `filter` is measured by the fragment. In a fragment after the end of the box, where only what overflows it is, they
  are those of an empty box where the fragment begins, as 5.5 has the origin of a transform there.
  An inline box with a mask, a clip path or a backdrop filter has a group for each of its pieces on the lines too, and for each block in
  its flow that broke it, which is masked and clipped by its own border box. Under `slice` the undivided box of a piece is as long as
  all pieces, one after the other. One that has none of the three, but a filter or an opacity, is one group, as in both browsers,
  and its filter is measured by the pieces together.
  Of a box that pages divide the undivided one is that of all pages (`glaypaint_painter_set_pages()`), an inline box's pieces included;
  `check-printed` holds the pages of `tools/pixels/print` to whole boxes that each page cuts.
* **A picture moved by a part of a pixel.** An edge that cuts an SVG image, and that of a scrollport whose background scrolls in it, are
  moved to whole pixels, and the image's own edge leaves out a pixel that it covers less than half (`tools/pixels/PROBES.md`, section 40).
* **A background under a rounded border.** Where an opaque border goes all the way round a rounded box (solid, groove, ridge, inset or outset,
  and no border image), its background, clipped to the border box, ends halfway under the border. A pixel that the border's outer curve covers in part
  has the border's color over what is behind the box, with none of the background's in it, as in both browsers.
* **Percentage padding.** The painter never resolves a percentage padding itself; the content box, for `background-clip`,
  `background-origin` and a replaced element's picture, is made from the padding layout used for the fragment. A fragment with none
  recorded is of a box padding does not apply to (a table's row or column), and its padding is zero whatever its style says.
* **Background layers.** `background-image` is a list drawn last layer first. Each layer resolves its picture (a `url()`
  asked of the content table (`image_request` when it has request modifiers such as `integrity()`, which is refused when the
  table has no such callback: a check the author asked for is not left out in silence), a gradient, `image-set()` by the
  device pixel ratio, `image()` with its color fallback),
  takes its tile size from `background-size` (CSS Backgrounds 3, 2.9, with CSS Images 3, 5.3 for the default size), the
  tiles from `background-repeat` and the position from `background-position` (the four-value forms, the logical
  longhands, calculations), and is clipped to `background-clip` and placed in `background-origin`. `space` and `round` are
  lowered, not approximated. A `repeat` or `round` tile may be a fractional length, and the picture is sampled at that length
  and from where the tile begins, with the edges of the tile covering the pixels they round to; `space` snaps each destination,
  as Firefox does, and a picture that is not repeated has its start and its size rounded each, as in Chromium (section 6). The size and the
  place are found in the box as layout left it, not in the pixels its edges round to: half of a free space is half of the box's own. The
  repeats of a picture begin from the rounded edge, one that ends in the box ends where the box's edge was rounded to, and one as long as
  the box covers the box's pixels. A slice, a cell and the canvas have their rounded area. `fixed`
  positions against the viewport through the root's chain. `local` on a scroll container positions the layer in the scrolling
  area (its percentage sizes and positions are of that area, and the layer moves with the offset) and clips it to the
  scrollport, so that nothing is drawn under the border or a scrollbar even with `background-clip: border-box`; `border-box`
  and `content-box` in `background-origin` are the scrolling area grown by the border widths and shrunk by the padding, and
  `content-box` in `background-clip` cuts at the scrolled content edge (both pinned browsers do this; Chromium and Firefox
  agree to the pixel). A repeating layer has at most 65,536 tiles, and a diagnostic when it would have more. Under a transform
  that leaves edges between pixels a repeated raster is one item with a repeating image paint, so that its tiles have no seams;
  a picture in an area with square corners is then cut to the area and not clipped to it, so that an edge is covered once. The tiles
  of another picture (a gradient, an SVG image) are then one fill with a pattern paint, whose copies are summed at a pixel. An area with
  round corners is filled in its outline where one picture covers it, and is a clip where tiles do, as in Chromium.
* **Pictures.** A raster is interned in the scene store as the caller decoded it (an orientation datum, a resolution and the
  color space come with it) and sampled with the scene's bilinear filter when enlarged and its area filter when reduced, or
  nearest-neighbor under `image-rendering: pixelated` and `crisp-edges`. A device pixel whose center is on the edge between
  two texels takes the earlier, which is what both browsers do. `image-orientation` (`from-image` or
  `none`) turns the picture before it is sized, so that a turned image has the shape its sizing uses.
* **Gradients.** Linear, radial and conic, and their repeating forms, are scene gradients drawn at the size of their tile
  (a conic one is a sweep repeated over one turn). Stops are fixed up as CSS Images 3, 3.4.3 says. A color hint in a
  gradient of the legacy colors is drawn as both pinned browsers draw it, not as the curve the text gives: nine straight
  pieces whose ends have the curve's colors (`tools/pixels/PROBES.md`, section 8). A hint within 1/4096 of the color line
  from one of its stops, where the browsers part, and a hint in a named space are drawn along the curve. The diagnostic of
  kind approximation says how far the pieces are from the curve. Interpolation is premultiplied. A
  repeating gradient whose first and last stops are at one place is the last stop's color, which both pinned browsers and
  the tests of web-platform-tests have where CSS Images 3, 3.5 has the average of its colors; one whose stops are less than
  1/64px apart is that average. A
  gradient interpolated in a space the scene carries (`srgb-linear`, `display-p3`, `a98-rgb`, `rec2020`) is drawn in it;
  any other is sampled (section 4). The painter does not dither: Chromium does (by one level in a
  smooth gradient) and Firefox does not, so a smooth gradient is an ENVELOPE case and a gradient with hard stops EXACT.
* **The `-webkit-` gradients** are the syntax of css3-images-20110217, as the Compatibility Standard says: an angle counts
  counterclockwise from east, a side or corner is where the line starts, and a radial one gives its position first. A
  corner's line runs from that corner to the opposite one, without the `to` forms' magic angle, as both browsers draw it.
* **Replaced content.** A box that layout gives as replaced content takes its picture from the content table, sizes it by
  `object-fit` (CSS Images 3, 5.5; `scale-down` is the smaller of `none` and `contain`), places it by `object-position` in
  the content box, both in the box as laid out, then puts its edges on device pixels, and clips it to the content box (rounded by the
  inner radii). An SVG image is lowered at the size before that rounding and fitted to the pixels, so that its
  `preserveAspectRatio` leaves no strip at an edge. With no
  table, or no picture for the element, it is an empty box and a diagnostic. `object-view-box` (CSS Images 5, 4), which
  markup computes to an `inset()`, is read against the picture's natural size; the view box it gives replaces the natural size
  and the ratio for `object-fit` and `object-position`, and the whole picture is drawn scaled so that the view box fills the
  object rectangle, so that what lies outside the view box shows up to the content box (a view box that reaches outside the
  picture shows the transparent space round it); a view box with no area draws nothing. A gradient has no natural size and
  takes the content box for its object size, which is how a gradient marker is 1em square. The marker image of a list item
  (`list-style-image`, the anonymous replaced box layout makes) is the image its style holds, asked of the content table as a
  CSS `url()` is; the pinned browsers put a fixed gap after it where Lists 3 gives a space, so the cases are analytic. Where a
  pseudo-element's `content` has several images, the box says which it is (`glay_box_content_image()`), and which style that
  `content` is of (`glay_box_content_style()`): an image that is a flex or grid item is an anonymous box with a style of its own.
* **Animated images.** The painter draws the picture it is handed and the caller keeps the clock: before each call to the
  content table it sets `GLAYPAINT_ContentImage::animation` to the element's computed `image-animation`, which affects every
  declarative image of the element (a replaced picture, backgrounds, a border image, a marker). Only the root element's value
  reaches the canvas background, even when the body gives the picture. The cases are analytic, because neither pinned
  browser's still capture says what the caller's clock does; the harness answers each value with a different frame.
* **Border images.** `border-image-source` takes the place of the border when its picture is valid (an invalid one is
  `none` and the border is drawn). The picture is cut by `border-image-slice` (numbers are texels for a raster and CSS px
  of the border image area for a gradient; percentages are of the picture), the corners are put in the corners of the area at the sizes
  `border-image-width` gives (numbers multiply the border widths, percentages are of the area, `auto` is the slice; sides
  whose sum is more than the area are all reduced by one factor), the edges are stretched, repeated (centered and cut),
  rounded or spaced at the scale of the side they lie on, and with `fill` the middle is drawn at the scale of the top
  and the left. `border-image-outset` grows the area. The radii do not clip it.
* **Refusals.** After each distinct style, the painter checks the table of section 7: any property whose computed value
  is not its initial one and whose row is still `refused` is reported, with the slice that owns it. `check-refusals` shows
  that a page using each of a set of such properties is refused by name and that a page using none is drawn.

### 12.1 Tables

Layout gives a table's parts as items of a kind of their own, before the blocks in the table, and its collapsed borders after them
(`<ghoti.io/layout/table.h>`); the painter draws them in the order they come.

* **Rows, columns and groups of them** (`draw_part()`). The background is positioned in the part's own box and drawn in each cell that begins
  in the part, whole where the cell spans out of it, and in none that is hidden (CSS 2, 17.5.1). `background-clip: padding-box` and
  `content-box` do nothing, as in both browsers (csswg-drafts 9916), for a part has neither padding nor borders; `text` cuts it. The radius
  of the cell cuts it, as CSS Backgrounds 3 says, and that of the part does not. A row and a row group have shadows and an outline, a
  column has none.
* **`empty-cells: hide`.** Nothing of the empty cell is drawn, its shadow and outline neither, nor the background of a part in its place
  (17.5.1, and Firefox).
* **Collapsed borders** (`draw_table_borders()`). Each piece that layout recorded is a straight rule from crossing to crossing, in the color
  and style of the side it names, its edges at whole device pixels. Who has a crossing is layout's; one of two sides that tie is drawn through
  it as well, so that it shows through a color with an alpha. Those of a hidden row, column or cell are drawn and those of a hidden
  table are not (Chromium). What a cell or a part draws once the borders are drawn, because it is a stacking context or positioned, is
  clipped inside them: otherwise it would cover them. The text leaves all of this undefined.
* **Borders between frames** (`draw_frame_borders()`). HTML has "an outer set of borders" in the frameset's color and "an inner set" in each
  frame's, and does not say how they look. Drawn is Chromium's one rule in each space between tracks that has a frame with a border beside it, as
  long as the frameset, the columns first, with a light and a dark line from three device pixels on. Its color is the text's gray where no
  attribute gives one, and the color of a single frame is not drawn.

### 12.2 Gap decorations

`column-rule-*` and `row-rule-*` are drawn in the gaps layout recorded in the container's fragment
(`GLAY_PAINT_GAPS`; `<ghoti.io/layout/gaps.h>`), over the container's background and borders and under its items. Three parts, each
knowing nothing of the one before it but its result:

* **Lists** (`src/gaps.c`). The width, style and color of a gap are the entries its number picks from each list. A `repeat()` is
  kept as one span with a count, so `repeat(1000000000, ...)` costs what it is written with. The entries after an auto repeater go
  to the last gaps, from the first of those entries on when fewer gaps are left than entries.
* **Stretches** (`src/gaps.c`). A gap is cut into the pieces its rule is drawn in: where an item lies across it, where
  `rule-visibility-items` finds no item, and with `rule-break: intersection` at every junction but one that items lie across on
  both sides. Each end is then moved by the inset of its kind, *junction* where another painted segment touches the crossing and
  *cap* elsewhere. `overlap-join` reaches past the middle of the crossing by half the crossing rule's used width, which is zero
  for a rule of style `none`, and is 0 at a cap. Where two tracks of grid lanes each have a gap that meets one junction, the
  wider of their two rules is the one covered (CSS Gaps names one crossing gap). Between flex lines a crossing is made of the gaps of both lines, no one of which is
  *the* crossing gap: pieces of a line's rule meet at its middle. What is looked at counts against `max_items`, because a
  grid's rules broken at every crossing are as many as its cells.
* **The rule** (`draw_rule()` in `src/lower.c`). A rectangle, a direction, a border style and a color, whatever laid it
  out. Its edges are snapped to whole device pixels around the middle of the gap. Dots, dashes, double lines and the bands of a groove or ridge are those of a square
  border's top or left side; `inset` is drawn as `ridge` and `outset` as `groove`.

Of the two pinned browsers only Chromium draws rules in flex and grid containers, so the cases (`gap-rule-*`) have its recordings alone.

## 13. Text

A line's run is one text item in layout's paint list; the painter reads the run through the text accessor (the glyphs,
their clusters, the run's rectangle and the style of the box that owns it) and draws it in `src/text.c`.

* **Placement.** Glyph positions are layout's, already scaled by the zoom. The run is drawn from its first glyph's origin
  with the glyphs placed relative to it. The baseline is rounded to a whole device pixel, and where the text is only moved and
  scaled each glyph's origin then goes where both pinned browsers rasterize it: across the device to the nearest quarter of a
  pixel, a half going up (a sideways glyph to a whole pixel), and down a vertical line to a whole pixel (`PROBES.md`, sections 2
  and 48), so no glyph moves more than half a pixel against its neighbors, and none along a horizontal line more than an eighth.
  `GLAYPAINT_Options::exact_glyph_positions` keeps layout's positions, for a list that stays vectors. A run that a quarter
  turn or a skew has moved (vertical text, synthetic oblique) is drawn through the chain's map composed with that turn.
* **Hinting.** Glyph outlines are given to the scene with its automatic light hinting, which both pinned browsers apply
  to a font with no hinting instructions of its own; `text-rendering: geometricPrecision` asks for none. The text of
  a formula has none either (`glay_box_math_text()`): layout makes a token's box as tall as the ink of the unhinted
  outline, the glyph drawn has to be the one measured, and what is no token stands in the same row. Stretched operators and roots are drawn unhinted too.
* **One shape.** Runs that follow each other in a line and are of one face, size, color and place in the chain are filled as one
  glyph run, unless something is drawn between them: their edges are then covered once, and letters that join from one box to the next
  (Arabic with a `span` in the word) have no seam where they overlap.
* **Color.** The fill is `-webkit-text-fill-color`, whose initial value is `currentcolor`. Any form of color is
  read (section 4).
* **Synthesis.** When the font match has no bold (or no italic) face for the weight (or style) the box asks for, the glyphs
  are emboldened by stroking the outline's center line with the width Skia uses, or skewed by the requested oblique angle
  (14 degrees when it names none). The advances never change: layout has already used the face's own. `font-synthesis-weight`
  and `font-synthesis-style` set to `none` turn each off, and `oblique-only` turns off the skew that would stand for an italic.

### 13.1 Decorations

`text-decoration-line` (underline, overline, line-through), `-style`, `-color`, `-thickness`, `text-underline-offset`,
`text-underline-position` and `text-decoration-skip-ink` are drawn in `src/decor.c`, run by run, under the glyphs (underline
and overline) or over them (line-through). Layout says which stretches of a line a decoration covers
(`glay_text_decoration_layout`); the painter says where it sits across the line and what it looks like.

* **Position and thickness** follow the pinned reference, measured and recorded in `tools/pixels/PROBES.md`, section 12:
  the ascent, the descent and the baseline are whole device pixels; a thickness that is a length is rounded to whole rows before
  anything is placed by it, as css-text-decor-4 asks ("The UA should round the actual value to the nearest integer device
  pixel"); an automatic thickness is a tenth of the font size, at least one row; an underline sits below the baseline by half its thickness (at least one row) unless an offset replaces
  that gap; `from-font` reads the face's own underline position and thickness, at the location of a variable face; `under` clears the descent.
* **A propagated line is the decorating box's.** Its thickness and position come from the font size of the box that set the
  decoration, over every run it covers, so one continuous line passes under a larger or smaller descendant. A descendant's
  `position: relative` offset along the line moves its text and the stretch under it, never the line's place across the line.
  Where a block decorates, and the text is in another block inside it, the decorating box is that inner block's own anonymous inline box, to
  which the decoration is propagated (css-text-decor-4 §line-decoration): a heading in an underlined `div` has a line as thick as the
  heading's font makes it, which layout names (`GLAY_TextDecoration::font_box`). Chromium does so; Firefox reads the font of the `div`.
* **On an initial letter** an underline is as far below the letter's own baseline, and as thick, as the decorating box's font has it, an
  overline is over the letter and beside a column a line is beside the letter's em box, as the pinned Chromium draws them. A line-through
  crosses the letter by the letter's own metrics: css-text-decor-4 places it anew where the size changes so that text "remains
  effectively crossed out", and Chromium's crosses the letter near its foot.
* **Styles.** `double` adds a second line one row clear; `dotted` and `dashed` follow the reference's dot and dash
  lengths and stretch the gaps to end the line on a mark. The line is all that its decorating box decorates on the line box: the marks
  go on through the runs in it, and ink that is skipped cuts them where it is, a dot across the cut too. `wavy` is the stroke of a sine whose period and swing grow with
  the thickness, clipped to each stretch.
* **Skipping ink.** Under `auto` or `all`, an underline or overline stays clear of the outline of every glyph of the run, by
  a clearance of the thickness (one device pixel at least, 13 at most) on each side, and its pieces end on whole device pixels. The outlines are flattened and the band is cut by the
  ink in the band and along its sample rows. A line-through is never interrupted.
* **One line under several runs.** Each run draws its part of the line. Where two parts meet at a fraction of a pixel both end at the
  nearest whole one, so that no lighter seam is between them, as in Firefox; Chromium shows the seam.
* **Insets, skipped spaces and skipped elements.** `text-decoration-inset` moves the start of the line in at the first
  fragment of the decorating box and its end at the last (out, where negative; one value is both ends; a percentage is of
  the box's whole inline size, or of the fragment's under `box-decoration-break: clone`); an amount longer than a fragment
  goes on into the next, which layout measures (`glay_text_box_fragments`). `auto`, which the draft leaves to the user agent,
  is half the thickness at each end, one device pixel at least and two at most, as in Chromium; Firefox takes an amount from
  the font size. `text-decoration-skip-spaces` set to `all`,
  `start` or `end` leaves the spacers, and with `all` the word separators too, bare; the initial value, which the draft itself
  questions, skips nothing, as in both pinned browsers as shipped. Chromium has the property behind a setting and skips as the text says for
  `start` and `end` (pixel case `text-decoration-skip-spaces-recorded`); there the initial value skips the spaces at the line's ends too. Preserved spaces at the ends of a line are
  decorated, also where an inline box holds nothing else. `text-decoration-skip-self` keeps an ancestor's line off the text of
  an element that says `skip-all` or the line's own `skip-` keyword. Both browsers leave a descendant inline box's margin,
  border and padding bare whatever `text-decoration-skip-box` says, which is what is drawn.
* **`spelling-error` and `grammar-error`** are the user agent's own lines, whose look the draft leaves to it: Chromium's, a
  one pixel wavy line of period six in red or in silver, whatever the other `text-decoration` properties say.

### 13.2 What a line holds that has no paint item

What stands for no text of a box (a hyphen, a `text-overflow` mark, the block overflow ellipsis, a leader's copies) has no
paint item of its own; the painter finds it from the line (`src/marks.c`) and draws it with the first item of the line, once
(a line with no text has one item for them, its block container's).
Emphasis marks have none either, and are drawn with the run they mark, in the order CSS Text Decoration 4 gives ("Painting Order
of Text Decorations"): shadows, theirs among them, underlines, overlines, the text, the marks, line-throughs. The text of a
ruby annotation is an item of the paint list (`GLAY_PAINT_ANNOTATION`), at its box's place in tree order: CSS Ruby 1 says
nothing of painting, so it is painted as any inline box (CSS Positioned Layout 4, "Painting order"), over its base with the base's decorations and under
the text after it, and with its box where that is positioned. Each run of that text is an item of its own and is drawn as a line's run is, in the
style of the box it is in, with that box's displacement, shadows, emphasis marks and lines (`ruby-annotation-content`): layout tells it by
`glay_text_annotation_run()`. A decorating box's line goes over the runs it decorates and, under `ruby-align: space-around`, over the half
shares at the annotation's two ends; a line of the ruby, or of what the ruby is in, stops at the base (CSS Text Decoration 4, 2.1). A highlight
is not drawn on an annotation's text: layout does not tell which bytes of the document it is. A hyphen has the style of the text its hyphenation point is in, the other marks the block's.
Each is drawn from where layout puts it, at its fraction of a pixel, as the same characters in the text would be: in both pinned
browsers the pictures of the two are the same (`marks-fraction`). An emphasis mark is a glyph of its font at half the
size (CSS Text Decoration 4, "scaled down 50%"; the three agree to the pixel, `text-emphasis-size`; where the font lacks the mark's
character the fallback font decides the size and the text leaves it to the user agent), centered on the character; ruby text and emphasis marks are drawn where layout puts their tracks. An initial letter's
runs are drawn as a line's are, each in its own box's style, with their decorations, shadows, highlights and emphasis marks, and the
letter's ruby after them (`initial-letter-text`). A face with color layers (`font-palette`) is drawn from
its outlines meanwhile, and is owned by step 5.3.2.

### 13.3 List markers

A marker is a run of kind `GLAY_TEXT_RUN_MARKER` and is drawn as any text run is, in the style of its `::marker`: layout has
already made its text from `list-style-type`, `@counter-style`, `symbols()`, a string or the `content` of `::marker`, and
placed it (outside, right-aligned to the item, or inside, the first thing on the line), so the painter adds nothing of its own.
In Ahem every counter style, `::marker` property, direction and device pixel ratio the cases try gives the same pictures as
both pinned browsers (`PROBES.md`, section 16). Two things are decided here:

* **`disc`, `circle` and `square` are the characters** CSS Counter Styles 3 names ("similar to" U+2022, U+25E6 and U+25AA)
  followed by a space, drawn from the marker's font, which is what layout's geometry is built on. Each browser draws a shape of
  its own, of another size and place, and the two differ from each other, so the cases for these are analytic with a reference
  page of the characters.
* **A marker with a half-leading of its own** (smaller than the item's text, with a fixed `line-height`) grows the first line
  by its descent below the text's, as Firefox's does and layout's marker model has it; Chromium leaves the line alone
  (`list-marker-small`, ruled for Firefox). A marker larger than its text gives the same picture in both.

### 13.4 `background-clip: text`

A layer, or the color, whose clip is `text` is painted over the border box in a group of its own and the group is cut to the
text (CSS Backgrounds 4, `background-clip`: "the intersection of the border box and the geometry of the text including any
decorations and emphasis marks in the element and its in-flow and floated descendants"). The cut is a second group composited
with destination-in, in which the same text lowering that draws the page draws the text of the element's subtree in opaque
black: the text color has no effect, a shadow is not geometry and is left out, decorations, emphasis marks and ruby come as they
do with the text, and a glyph goes through the same chain of clips and transforms as the text it stands for. The list is scanned
whole, because a descendant's text can come before the element's own background (a context of negative `z-index` in an
ancestor) or after it. Where the browsers split, the decisions are:

* **Decorations and emphasis marks are in the geometry,** as the text says (Chromium; Firefox leaves them out).
* **Only the border box's part of the text** is shown, so a translucent border shows none of the background under it
  (Chromium; Firefox shows the background under the ring).
* **An absolutely positioned or fixed descendant's text is not in the geometry,** neither being in-flow or floated (Firefox;
  Chromium includes it). A relatively positioned one is in-flow and is.
* **A floated descendant's text is in the geometry,** at any depth, though a float is painted before the lines (Chromium; Firefox
  leaves it out).
* **A descendant's transform carries its text's place** (Firefox; Chromium cuts to the untransformed place), and **its opacity
  does not thin the background** (Chromium; Firefox applies it): the geometry is where the text is, not how it is painted.
* **The color takes the clip of the last layer,** after the list is repeated or cut to the number of layers; a list longer than
  the layers does not reach it.
* **The root's, or the body's, background that went to the canvas** is the canvas's whatever the clip says: it fills the viewport.

### 13.5 Color fonts and `font-palette`

A glyph of a face with a `COLR` table is drawn from the font's own description (`src/colorglyph.c`): the font records it, version
0 layers and version 1 paint graphs alike (gradients of every extend mode, sweeps, transforms, composite and blend modes, clip
boxes, variations), in the encoded space both browsers composite in; a glyph the table does not describe is its outline in the
text color. A paint graph that names itself, or runs past the font's walk bound, is drawn as nothing, as both browsers draw it.

* **The palette is one per element, the scene's is one per list.** A picture has neither a palette nor a foreground, so each color
  glyph is recorded into a list of its own and written into the page's list with every palette and foreground paint, and every
  such stop of a gradient, replaced by the color it names. Everything else is copied as the font recorded it, the maps composed
  with the run's, so a glyph under a rotation or a scale is the same glyph turned.
* **`font-palette`.** `normal` is palette 0; `light` and `dark` are the first palette the font flags for that background, else 0;
  a dashed name is the last `@font-palette-values` rule of that name whose `font-family` names the face's family, read through the
  caller's `GLAYPAINT_Content::palette_values` (the CSSOM is the caller's, as is the family match). Its `base-palette` is a number,
  `light` or `dark` (a number past the font's palettes is palette 0), and `override-colors` replaces entries of the chosen palette:
  an index past the palette is ignored, a repeated index takes the last. The text color is the font's foreground paint (index 0xFFFF).
* **A shadow and the mask of `background-clip: text`** take the silhouette of a color glyph: its layers in one color, the alpha of
  the layers kept, so the glyph's own colors never show in a shadow.
* **A picture glyph** (`CBDT`, `sbix`) is the image of the smallest strike at least as large as the font size, else of the
  largest, scaled to that size and placed by the font's bearings; `sbix` draws the outline over it where the font asks. Its
  shadow and text mask are the image's alpha in one color. Chromium draws `sbix` and Firefox does not; css-fonts-4 counts
  it among the color formats, so the painter draws it.
* **An SVG glyph** (`SVG `) is drawn from the font's document: the document is read as definitions and its element `glyphID`
  used, a font unit to a unit, with the text color as `currentColor` and the palette's entries as `--colorN`; a shadow is the
  silhouette. Firefox draws these and Chromium does not. A `COLR` description of the same glyph is preferred.
* Synthetic bold is not applied to a color glyph; the case `font-palette-synthetic-bold` records what
  the browsers do.

### 13.6 Decorations of columns

A line of a vertical, sideways or turned run is built in a frame of its own: `u` along the reading direction, `v` across toward the
under side, the baseline at `v` = 0, and the page's `x` = baseline - `s` * `v`, `y` = `s` * `u` with `s` = 1 for a column whose over
side is on the right and -1 for `sideways-lr`. The thickness, the dashes, the double line, the insets, the spaces and the ink the
line keeps clear of are the row's, worked in `u` and `v`; only where the lines stand differs, and that is the pinned Chromium's
(PROBES.md section 20): the baseline of an upright run lies half the difference of its rounded ascent and descent from the central
axis, the underline of `sideways-*` under is `floor(typographic descent) + 1` below it and that of `vertical-*` stands off the
em box, `text-orientation: sideways` takes the sideways rule, and a column's ink gaps keep the thickness clear and end on whole rows.
A wave over or through a column stands nearer the over side than a turned row would (PROBES.md, section 20), and a line runs
straight through an upright composition, which is narrowed across the column only when it is wider than the em.

### The characters beside the runs

Each run of glyphs the painter records carries the characters it stands for (the scene's run text), for a sink that keeps text as
text. It changes no pixel. The text is the content's, as it is copied and searched: `text-transform` does not change it (CSS Text 3,
2; Chromium and Firefox copy the same), so the two glyphs of an uppercased "ß" are one cluster of that letter, and white space that
collapses is one space, or one line break where breaks are preserved. A segment break between two wide characters that are not
Hangul, or beside a zero width space, leaves none (CSS Text 3, 4.1.3; Chromium copies a space there and Firefox mostly none). The
punctuation rule of Chinese and Japanese content is not asked: both browsers copy a space there, though the line is drawn without
one. The block ellipsis and `text-overflow` marks stand for no characters, as neither browser copies them. The text is in logical
order, with one cluster per glyph.

A sink reads the runs in the order of the list. What follows some text of a line (a hyphen, the block ellipsis, the `text-overflow`
mark at the line's end, a leader's copies) is drawn after the run of that text; what precedes all of it with the line's first item;
the outer shadows of each with the first item still, under the whole line. Otherwise the order is CSS's painting order, which is not
reading order where the two part: floats (a floated `::first-letter` among them) are painted before the block's other text, and
positioned boxes and stacking contexts in their layers. Text that `text-overflow` or a line clamp hides is not drawn and so is not
in the list.

 Where one text is drawn by more than one item (a stroke and a fill, a synthetic bold),
the first takes the characters and the others a text of none, and so do text shadows and emphasis marks. A hyphen that layout added at a break stands for one soft hyphen
(U+00AD), whether it hyphenated the word itself or broke at a soft hyphen of the source, whose own glyph then carries nothing
(ISO 32000-1, 14.8.2.2.3; CSS Text 3 has hyphenation leave the content as it was). A hyphen the source wrote is a character like
any other. The
mask of `background-clip: text` takes them only where the text itself is painted in no color. A glyph drawn as a picture (a color
glyph, a bitmap strike, an SVG glyph) or as a path (a sheared outline, a centerline stroke) has no run to carry them.

## 14. Clips, scrolling and scrollbars

Layout gives the chain; the painter gives each node its map and each clip node its shape (`src/scroll.c`, `src/clip.c`,
`src/scrollbar.c`).

* **Scroll offsets.** The caller's view source says where each scroll container is scrolled, as logical offsets from the
  initial position toward the end edges (CSS Overflow 3, 2.2: a horizontal offset in a right-to-left box, or a block offset
  in `vertical-rl`, is measured from the right edge). The painter holds an offset to the range the scrolling area leaves
  (an offset may go below zero by the scrolling area's reach toward the start: a
  reversed flex container's overflow, or in the block axis content alignment's),
  and shifts the container's content by the offset's
  opposite, in the physical directions of its flow. The viewport is the scroll node whose fragment is the initial
  containing block's; its offset is asked of the root element, and a fixed box's chain starts at the root, so it is not
  moved by it.
* **Sticky and anchor shifts.** The sticky shifts are layout's, asked once for each scroll container at its offset and
  added to the nodes of the boxes that are sticky. An anchor node's shift is how far its anchor's chain has moved from
  its own parent's, plus the offset remembered, in the axes it compensates in (CSS Anchor Positioning 1, 3.3); an anchor's
  chain can come later in the list than the node that uses it, and can hold further anchor nodes, so each node's move is
  worked out once, iteratively.
* **Clips.** A clip node's rectangle is layout's: for a scroll container the padding box (the scrollport and the gutters),
  for another clip the overflow clip edge (the padding box moved by `overflow-clip-margin`, per side and per visual box).
  It is rounded only when both axes clip. Its corners are the border radii less the border widths, and a clip edge outside
  the border edge takes the corner shaping of an outer box shadow of the same spread (CSS Backgrounds 3, border-radius
  outset): a radius larger than the outset grows by it times a factor that leaves a small radius and a large outset
  nearly sharp, and a square corner stays square. A scroll container with scrollbars is cut twice, by its padding edge and by its scrollport, so
  that what lies under a transparent track is not shown.
* **Scrollbars.** The gutters are layout's (their thickness from the environment: the platform's `auto` and `thin`
  widths; `scrollbar-width: none` has none), and the painter fills them. The look of a scrollbar is the user agent's, and
  the pinned browsers differ (Chromium draws arrow buttons and a pill, Firefox a thin pill; neither screenshot shows the
  root's), so one flat design is drawn for every box: a track the whole length of the gutter (the corner where two
  scrollbars meet belongs to the block-axis track), and a pill thumb inset a quarter of the thickness (rounded to a device
  pixel) on each side, whose length is the scrollport's share of the scrolling area of the track (at least twice the
  thickness) and whose place is the offset's share of its range, reversed for a reversed axis. A scrollbar with nothing to
  scroll has its track and no thumb; a gutter reserved with no scrollbar is empty. `scrollbar-color` gives the thumb and
  the track, `auto` the light platform pair. Scrollbars are drawn with the box's decorations after its border, and a rounded corner
  of the box does not cut them (Chromium's reading, which the text leaves open; Firefox squares the corner). `overflow: overlay` is the legacy alias of `auto` (Overflow 3), and an overlay scrollbar
  of a platform is the caller's: a thickness of zero from the environment gives no gutter and no bar. The viewport's
  scrollbars are drawn over everything the page drew, in the viewport and not moved by any scroll or clip, with the root
  element's `scrollbar-color` and from the initial containing block's fragment; the page itself lies where the gutters at the
  left and top leave room (`scrollbar-gutter: stable both-edges`, or a vertical bar the environment puts on the left in a
  right-to-left page). The option `scrollbar_buttons` of the painter, off by default, adds a button at each end of a track: a
  square the thickness of the bar with a triangle in the thumb's color (a quarter of the thickness high, at least a pixel, and
  twice as wide), and the thumb runs between the two squares; a track shorter than two squares has none.
* **Containment.** `contain: paint` (and `strict` and `content`) and `content-visibility: hidden` or `auto` are clips and
  skipped contents that layout has already made, in the chain and in what it paints; the painter draws what it is given.
* **`position-visibility`.** Layout hides a box whose default anchor is wholly clipped, at the scroll offsets the view
  source gives it, and the painter draws nothing of a hidden box or of what is in it, whatever `visibility` they say; the caller's offsets must therefore be known to the view
  source when layout runs, not only when the painter does.

What the pixel gate says about it. A scrollbar's shape is not recorded in a browser: thumbs are compared with a page of
boxes that draws the same design (`scrollbar-thumb-*`, analytic cases, with the ink and mass tolerance of text since the
pill's edge is blended); the gutter and the track are compared in each browser, with the same opaque color for the thumb
and the track (`scrollbar-chromium-*`, `scrollbar-firefox-*`), so that the browser's own thumb does not show. Where a
browser differs from the text or from the other it is recorded in one only, or not at all: Chromium reserves no gutter
for `scrollbar-gutter: stable` on `overflow: hidden`, which Overflow 3 says it does (the case is Firefox's); Chromium
draws the scrollbars of a box with a border radius unclipped at the rounded corner and Firefox squares the corner, and
the text is silent, so the painter follows Chromium (`scrollbar-chromium-radius`); and neither pinned browser applies the per-side or logical
`overflow-clip-margin-*` longhands, nor a negative margin on the longhands, so those, a negative margin, the root's
scrollbars (in neither screenshot; the render gives the viewport a thickness only in those cases, `scrollbar-root-*`), the
arrow buttons (`scrollbar-buttons-*`, whose reference draws the arrows as borders) and a zero thickness are analytic cases. A
scroll position is applied after layout (the painter shifts what the scrolling moves), which is what a page does between
two layouts; a case that is to be laid out again at its positions, because position-visibility is judged there, says
`scroll-layout: after`.

The pair of the color scheme is in section 19.

## 15. Groups: opacity, isolation and blending

A stacking context whose style asks for an effect is a scene group (`gshscene_list_group_push` with the opacity and an operator), and
the rest are only a place in the paint list's order. The rule, in `src/group.c`, is decided once for a list before anything is
drawn, because a context becomes a group for a reason that is its child's: a context is a group when its own opacity is below one
(after the eight-bit quantization both pinned browsers apply), when its `mix-blend-mode` is not
`normal` (the operator is the mode, `plus-lighter` the scene's `plus`), or when a context directly inside it blends. Opacity and
blend are one group, since the scene applies the group's opacity and then its operator, which is the order Compositing and Blending
1 gives. `isolation: isolate` alone makes no group: layout has already made the context, and an isolated group no child blends in
is the picture it would be without one. Every group is isolated, which is what every stacking context is in the text
(`compositing-1` "isolatedgroups"), and what the browsers draw for each context layout makes: a positioned box with a `z-index`, a
flex or grid item with one, a transform, `opacity` below one, `will-change` of any of those, `isolation`. A plain parent, a
`position: relative` one without a `z-index` and an `overflow: hidden` one make no context, and a blending child blends with the
nearest group above them (`PROBES.md` 13). An inline `svg` with a shape in it that blends counts as a blending child, because its
drawing blends with what is behind the `svg`. The content of a `foreignObject` is a stacking context whole (SVG 2, 3.4), so there the
outermost context is a group for its children too, though the effects of the `foreignObject` are the drawing's that holds it.

**The root context.** The root element's own context is a group for its own effects only. A blending child of the root blends with
the page, not with a group that holds the root's content, so that the root's background, which is the canvas (CSS Backgrounds 3,
"special-backgrounds"), is under it. The root's own opacity and blend mode apply to the root element group, canvas included
(`compositing-1` "pagebackdrop"); the root's opacity is therefore drawn over the initial backdrop, and a blend mode of the root
blends with it.

**What a blend sees.** A blending element blends with the group it is in, and with nothing where that group has painted nothing:
both pinned browsers draw the element as it is there, and neither blends it with a white page (`PROBES.md` 13). That holds for the
canvas too: the root's background layers, when `background-blend-mode` asks, are an isolated group of the canvas's color and
layers, and a layer over no color is the layer as it is, over a translucent color it is mixed by the general formula for a backdrop
that is not opaque. The painter fills no page of its own, with one exception: both browsers give a backdrop filter the white of
their window to read, so a page with a `backdrop-filter` and no `mix-blend-mode` has its default canvas drawn.

**Clips and groups.** A scene clip in force when a group begins applies to the group's result, and one pushed inside is popped
before the group ends. The painter's clip chain is lazy (a node's chain is pushed when something is drawn in it), so a box whose
chain does not hold an ancestor's clip, a fixed one under an `overflow: hidden` parent, would otherwise be cut by a clip it
escapes, as a group result. Every open clip is therefore popped before a group begins and before it ends, and the chain is pushed
again inside the group for the next item. Groups and clips nest within the scene's depth, which is a limit reported as any other.

**`background-blend-mode`.** If any mode of the list is not `normal`, the element's background color and layers are one isolated
group, so that they blend with each other and with nothing behind the element (`compositing-1` "background-blend-mode"), the
border is drawn over it, and each layer with a mode is drawn in a group whose operator is the mode. The list repeats over the
layers, and modes past the last layer are not used. On the root (or on the body whose background went to the canvas) the group
holds the canvas's color and layers, and the root's border and the rest are drawn over it. `plus-lighter` is not a value the
Chromium of the pin accepts here, and Firefox does; the painter takes it as the keyword it is.

**`cross-fade()`.** The mix is the weighted average of premultiplied colors (CSS Images 4, "cross-fade() Painting"). The weights
are normalized as the text says, and the arguments are drawn each in a group whose opacity is its weight and whose operator is
`plus`, inside one isolated group, which is exactly that average and leaves what is not covered transparent. The natural size
is the weighted average of the sizes of the arguments that are images with one (a color or a gradient has none). Neither pinned
browser draws the unprefixed function as shipped. Chromium has part of it behind a setting: no color with a percentage beside
another color, no picture for a mix of colors alone without a `background-size`, and each argument rounded to eight bits for
itself. Where its picture is the exact mix to within a level the case is recorded from it (`group-crossfade-weights`,
`-omitted`); the other cases are analytic, with a reference page built from isolated `plus-lighter` groups that both draw.

**`filter()`, the image.** The image function of Filter Effects 1 is drawn as the text has it: the image at its concrete object
size, then the functions, whose lengths are the page's and are not scaled with the image, in the space of the box, so that a
transform turns their result. The filter region is the image's rectangle, "since the dimension and origin of the original image must be
preserved", and a blur's edge mode is `duplicate`. The natural size is the image's; a `border-image` slices the filtered image as it
would the image, and the lengths are not scaled with the slice (web-platform-tests' filter-function-006.html); a slice under a blur, a shadow or a referenced filter is drawn from the whole filtered
image, so that where it is made larger its edge is blended with what is next to it, as that of an SVG image's slice is. In the tile of a repeated background the region is the cell with a pixel around it, as for any picture in one.
Neither pinned browser has the function, so its cases are analytic, with a page that filters an element as their reference. The
`<string>` the text of 2026-10 also took was removed (w3c/csswg-drafts issue 14833).

**The rounding ruling.** The scene rounds an alpha to the nearest level where both browsers truncate: every composite of a group
or of a translucent color in the two browsers is `round(s*k/255) + d - ((d*k + 255) >> 8)` per channel for a source `s` of alpha
`k/255` over a backdrop `d` (Chromium's opacity and colors and Firefox's colors, without exception over the whole of 12288
sampled triples; Firefox's `opacity` is a different, near formula), and the scene's answer differs from it by one level in about
a third of the triples and never by more. That is a decision of the scene's sink, which this library does not own, and the
ruling is the bound: the cases where our picture is off by one level from a pair of recordings that agree with each other are
rulings of the class `ENVELOPE` in `tools/pixels/rulings.tsv`, which holds our pixels to the envelope of delta one even when the
recordings are bit-identical (the class `FILTER` does the same for resampling, section 6), and the delta the gate may not exceed
is the pin: `tools/pixels/MEASURED-RENDER.tsv` shows the largest difference of every case of the family, and none is above one.
A case that is exact stays exact. The measurement, its formula and the candidates it rejected are `PROBES.md` 13.

**The other effects.** `filter` (5.9), `backdrop-filter` (section 16), `mask` and `clip-path` (section 18) are drawn: the context they make is a group here, and its effects are applied in the order the text gives. A transform makes a context and a group
(section 17). The painter groups exactly the contexts that layout's paint list has. `container-type` and `offset-path` are
stacking contexts in the text of their drafts and in neither pinned browser, whose blending children blend with the page past
them; no case asserts either, and the difference is a question for the text.

## 16. Shadows and filters

`src/shadow.c` reads and draws shadows, `src/filter.c` lowers filter lists, and the hooks are one call each in `lower.c`
(`draw_box_shadows`, `backdrop_draw`, `group_begin`) and `text.c` (`shadows_draw`).

**A box shadow** is the shape of its shadow filled in the shadow's color, the Gaussian blur of the scene applied to it by a
group of one `GAUSSIAN_BLUR` primitive (standard deviation half the blur radius, the region left to the sink, sRGB, the edge
transparent), and a clip that keeps it out of the box. The list is drawn last to first, so that the first shadow is on top. An
outer shadow is drawn under the background, clipped by a ring: a rectangle that holds the shadow and its blur, with the border
edge cut out of it by the even-odd rule. Its shape is the border edge, spread by the spread distance (the width and the height
stopping at zero) and moved by the offset, each radius going through the outset-adjusted border radius of Borders 4 (the same
function `overflow` clips use, `clipmath.h`), so that a radius smaller than the spread stays nearly square and a square corner
stays square. An inner shadow is drawn after the layers and before the border: clipped to the padding edge (the border edge taken
in by the border widths, its radii by the same), it fills what lies outside the shape the padding edge makes when it is taken in
by the spread, moved by the offset and its radii reduced by the spread (a hole with no area leaves the whole padding box
shadowed). A square corner stays square there as well: a negative spread taken from a radius of zero gives one as large as the spread, which
neither browser draws. A corner with a radius has it, however small, as in Firefox; Chromium applies the outer shadow's adjustment. A shaped box (`corner-shape`) keeps its corner parameters, and the corner points they are cut from move with the
offset. The measures are device pixels, the zoom and the ratio applied; the blur's deviation is multiplied by the scale of the
box's map to the device, and an offset turns with the box because the shape is filled through the box's map. A box broken over
lines under `box-decoration-break: slice` casts the shadows of the unbroken box, cut where the box is cut.

**A blur under a map that is not a similarity** (a skew, or unequal scales) cannot be a group of the scene, whose deviations are
along the device axes. What is blurred is drawn into a picture in the box's own space, blurred there and drawn through the map
(`glaypaint__filtered_instance`), which is what both pinned browsers do; box shadows, text shadows and the spatial functions of
`filter` share the one function.

**A text shadow** is the run, with its decorations, drawn once for each shadow in the shadow's color (the text's own color, also
transparent, is not read) moved by the offset in the run's own space and, when it has a blur, inside such a group, and drawn
before the run and its decorations are. The shadows of emphasis marks
are drawn with those of their text, under it; ruby annotations, hyphens and ellipses cast theirs where they are drawn. A spread outsets every point of the glyph outlines, with round corners. An `inset` shadow is
drawn over the text, seen inside the glyphs only: the canvas around them, moved, with the hole it is cast through shrunk by the
spread (CSS Text Decoration 4). Neither pinned browser reads a spread or `inset`, so the cases of both are analytic.

**A filter** is one scene filter on the group of the stacking context that has it, which is why the group plan counts a filter or
a backdrop filter as an effect: the filter applies to the group's picture, and the opacity and the blend mode after it, as the
draft orders them. Each function of the list is one primitive, in list order, in sRGB: `grayscale()` and `sepia()` the matrices of
Filter Effects 1 ("Shorthands defined in terms of the filter element") with the amount limited to `[0, 1]`, `saturate()` and
`hue-rotate()` the scene's own matrix types, `invert()` and `opacity()` tables of two entries, `brightness()` and `contrast()`
linear transfers, `blur()` a Gaussian of the deviation it gives, and `drop-shadow()` the scene's `DROP_SHADOW`, whose third length is
a deviation and not a shadow radius. A blur of nothing is the identity and has no primitive. The scene draws a group only inside
the target, so an application that draws the list draws over the rectangle of `gshscene_filter_reach()` with the page as its extent, and
keeps the page: a shadow of a box past the edge, or a blur of one, comes into the page in both browsers.

**A backdrop filter** is a group of the scene in its backdrop mode with nothing in it, drawn before the element's own group
begins and clipped to the border edge (rounded as it is), so that the picture the page has painted so far is what the filter
processes; the weight of the filtered backdrop against the plain one is the element's opacity. A blur of a backdrop takes the
border box as its input and mirrors it at the edges (the scene's mirrored edge mode), as Filter Effects 2 has it.
Under a map that only turns the box the edges mirrored at are the bounds of the turned box, as Chromium has it, and the result
is cut to the box by a mask, so that the filter reads what is beside the outline. A skewed box, and a `url()` graph that needs the box's own
space, are read into that space: the backdrop group is in a picture whose unit is the box's CSS pixel, instanced through the box's
map, and the sink takes the turn and the slant out before it filters. A map that scales the two axes unevenly without turning is
blurred along the page's axes by the spread it gives each, which is exact there. A list with several `url()` references is one
scene filter, the graphs chained and their `feImage` pictures joined.

**`url()` in a filter** names a `filter` element of an inline SVG, and the vector library's effects lowering builds it
(`src/effects.c`). A reference to nothing that is a filter makes the whole list do nothing (Filter Effects 1), where one pinned
browser skips the one function and the other draws nothing at all.

**Another document.** A `url()` of `filter`, `clip-path` or `mask-image` whose fragment is not the page's own is followed through
`GLAYPAINT_Content::document_element` (the URL without its fragment, and the id); the page's style sheets do not reach that
document. A `mask-image` of another document is a mask element where its fragment is a `mask` there, and otherwise an image. A
reference the caller cannot follow names nothing. One with request modifiers (`integrity()`, `cross-origin()`, `referrer-policy()`)
is refused, since `document_element` is not told of them.

What SVG in the page names outside its own document (an image or `feImage` file, a `clipPath` or `use` target of another document) is
asked of `GLAYPAINT_Content::resource`, which gives the bytes; without the callback the reference is refused. An SVG used as an image
asks for nothing: what it names outside its bytes is not there, and draws nothing.

An effect's SVG that references elements of another `svg` of the page is lowered as a copy holding those elements, styled as
their originals are (section 21, "What an `svg` names elsewhere in the page").

**The step limit.** A filter list is at most 8 steps (a run of functions is one step, each `url()` one more); a longer list is
`GLAYPAINT_ERR_LIMIT` (section 10).

**Spread of stroked and color text.** A shadow's spread (or an inner shadow's erosion) of stroked text widens (narrows) the stroke
and the outlines with round corners; of color glyphs, and of a dashed stroke, it dilates (erodes) the silhouette as a whole, whose
corners are then a square's.

**The pixel gate.** Blurs are held to the class `BLUR` of `tools/pixels/TOLERANCE` (two levels from a picture the browsers agree
on, and from the range of the two where they differ, which for a box shadow is Chromium's Gaussian against Firefox's three-box
rule), `PROBES.md` 14 has what was measured, and the rows of `rulings.tsv` for the family say which browser is followed where they
split. A render that the scene refused in part is a refusal of the render harness, not a picture.

## 17. Transforms

Layout does all the matrix arithmetic. For each element it composes `translate`, `rotate`, `scale`, the offset transform of
Motion Path 1 (`offset-path`, `offset-distance`, `offset-rotate`, `offset-anchor`, `offset-position`) and the `transform`
list, about the transform origin and the reference box `transform-box` names, into one column-major 4 by 4 matrix on a
transform node of the chain, and says whether the node *flattens*: its parent does not preserve 3D, so the depth of the points
it maps is dropped. The painter composes the nodes and draws; it does not read these properties (`src/transform.c`, `src/lower.c`).

* **The map of a node.** The chain is a product `T = T_parent * M`, with `M` the node's matrix in device pixels (a translation
  grows by the pixel ratio) and, for a flattening node, with the third row of `M` and its third entry of the last column zero,
  so that what a parent's depth would give a child is not carried. A chain of matrices of the plane stays six numbers, which is
  what the scene takes, and its arithmetic is the same as it was before 3D matrices were allowed. A chain that has a depth keeps
  its 4 by 4 matrix, and is drawn when the matrix maps the plane z = 0 to the plane by an affine map: the points are
  `(x, y, 0, 1)`, so only the first two columns and the last count, and the map is the one they give when the matrix does not
  vary `w` with `x` or `y`. A `rotateY(40deg)` or a `translateZ()` with no perspective is therefore a narrower box or a box
  that has not moved, as both pinned browsers draw it, and `matrix3d()` with a zero fourth row likewise.
* **What is refused, and who owns it.** A box in a 3D rendering context is drawn as section 5 says; what it does not draw is refused by
  name there (5.11b.1). Nothing in a flat context is refused.
* **Boxes are snapped in their own space.** A box's edges are rounded to device pixels before its map, as with every
  box (`PROBES.md` section 2), so a box that is moved by a fraction of a pixel keeps the edges it has and is moved by the
  fraction, and a box that is turned has its rounded edges turned. Text keeps its pen position along the line and rounds its
  baseline where it lands on the device, so a box moved by half a pixel has its text a whole pixel lower (`PROBES.md` section 15).
  Text under a map that scales or turns is not asserted by a case for a real face: its outlines differ from the browsers'
  in the rows a hinted outline takes and in the coverage of the edges (`PROBES.md` section 15).
* **The canvas.** The background of the root goes to the canvas, and the canvas is the viewport's: it is not moved by the
  transform of the root element. Its color is the viewport's, and its layers (images, gradients) are positioned against the root's
  box where it is without its own transform, in the chain without the transform nodes of the root's own fragment. A transformed
  `body` whose background went to the canvas likewise does not turn it. The root's border and its descendants are drawn turned.
* **`backface-visibility`.** A box with `hidden` whose own transform node flattens, and whose matrix turns the back of its plane
  toward the viewer, is not drawn with its whole subtree: what it holds is flattened into its plane, so nothing of it faces the
  viewer. The test is geometric, the sign of the z of the plane's normal taken through the inverse of the matrix, which both pinned
  browsers apply; the text's own steps give the sign of the third diagonal entry and its note says that is not sufficient. A
  mirror (`scaleX(-1)`) is not a back; a matrix that cannot be inverted has none. A child is judged by its own matrix, in the plane its
  parent flattens it into. A box in a 3D rendering context is judged when its plane is placed (section 5): the box's own `backface-visibility`, not its parent's.
A transformed box turns about its border box as it is drawn, snapped to device pixels, except where it reaches the eye plane.

## 18. Clip paths, masks and border shapes

`clip-path` and `clip` (`src/clippath.c`), `mask-*` and `-webkit-mask-*` (`src/mask.c`) and `border-shape` (`src/bordershape.c`).
All three are built from the shape waist's paths, clips, soft masks and group operators; nothing is rasterized by the painter.

* **Order.** A box's effects are applied as css-masking-1 "Order of Operations" gives: the filter, then the clip, then the mask,
  then the opacity, and then the blend. A `clip-path` is a scene clip pushed around the box's whole group, after the clips of its
  chain are closed, so it also clips the descendants the box paints. Its map is the box's own (a transform moves it, as it moves the box).
* **Reference boxes.** `border-box`, `padding-box`, `content-box`, `fill-box`, `stroke-box`, `view-box` and `half-border-box` are
  read from the box's own geometry; `fill-box` is the content box and `stroke-box` and `view-box` the border box, as for a box
  that is not an SVG element. `margin-box` takes the used margins, which layout's paint item carries (percentages and `auto`
  resolved). A lone box keyword clips to that box's edge, rounded as the box is. The default is `border-box` for
  `clip-path` and `half-border-box` for a single `border-shape`.
* **Shapes.** `inset()` (with radii, and `rect()` and `xywh()`, which markup computes into it), `circle()`, `ellipse()`
  (`closest-side`, `farthest-side`, lengths and percentages of the reference box; a keyword mixed with a length is invalid),
  `polygon()` (with `nonzero` or `evenodd`, and the vertex rounding of css-shapes-2), `path()` (the full SVG path data, with arcs
  converted to the scene's curves) and `shape()` (every command, `by` and `to`). A shape that is invalid, or a `path()` string that
  is not path data, clips nothing; one with no area clips everything. `clip-rule` applies to the shapes of SVG graphics elements, so a box takes its rule only from the shape (`polygon(evenodd, ...)`).
* **`clip`.** The deprecated `clip: rect()` applies to an absolutely or fixed positioned box only, as `auto` does everywhere
  else, with its edges taken from the border box.
* **Masks.** Each `mask-image` layer is drawn as a background layer is (position, size, repeat, origin and clip are the
  background's own code, with `no-clip` meaning the whole surface), and the layers are composited bottom to top by `mask-composite`
  (add, subtract, intersect, exclude; the bottom layer's is ignored) into one picture. `mask-mode` (`luminance` reads the
  layer's luminance; `alpha` and `match-source`, which is alpha for an image, read its alpha) selects the soft mask's reading. A layer that is `none` adds nothing; an image that cannot be shown is a layer
  of transparent black, which hides the box, as both pinned browsers do. The `mask-border` picture is the border image of section
  12 drawn into the mask (the middle opaque white unless `fill`), and masks the box a second time. `mask-type` applies to SVG
  elements and so has no effect here. The `-webkit-mask-*` and `-webkit-mask-box-image-*` properties are the same properties for
  markup.
* **`border-shape`.** One shape is a stroke of the border width centered on the shape; two shapes are the area between them. The
  background is clipped to the outer shape and the box's own `border-radius` is ignored while a shape is given. The border is
  solid whatever its style, in the color and width of the first side that has one (block-start, inline-start, block-end,
  inline-end). A `dashed` or `dotted` outline is dashes or dots, laid out as a border's, along the line half the outline's width
  outside the shape, which begins where the shape's path does, and cut to the outline's band. A box shadow is cast by the outer path (the stroke's outer edge, for one shape) and an inner one by what is outside
  the inner path; `overflow` clips to the inner path. The inner edge of one
  shape's stroke is no clip the scene has, so that clip is a masked group. A blend under it sees the page, and so does a backdrop filter.
  The picture of a replaced element is clipped by the inner shape too, where its `overflow` is not `visible`.
* **`url(#id)`.** `clip-path` and `mask-image` naming a `clipPath` or `mask` element of an inline SVG are built by the vector
  library's effects lowering; the page's cascaded declarations reach into that SVG (section 21). A `mask-border-source` naming a mask masks
  nothing, as both pinned browsers do.
* **A backdrop under such clips.** The filter is drawn at the page's level, so that it reads what is behind the element, with the
  masks of every such clip above the box, and a turned box's outline, composed into one mask on its own group. `mask-clip` has no `text` keyword in CSS Masking 1; the declaration is invalid and markup drops it, which is what the
  `mask-clip-text` case records.

## 19. Color scheme, forced colors, highlights and widgets

**Used color scheme.** Markup gives each element's used scheme. The painter reads it for what it draws itself: the canvas when
neither the root nor the body gives a color (the system color `Canvas` of the root's scheme, white in the light one), and the pair of a
scrollbar whose `scrollbar-color` is `auto` (dark `#9f9f9f` on `#2c2c2c`, forced `CanvasText` on `Canvas`). `font-palette: normal` is
the font's default palette under any scheme, as in both pinned browsers, where CSS Fonts 4 says a user agent should take the first
palette the font marks for the scheme (csswg-drafts issue 7783). System colors in computed values are markup's to resolve
(its environment's palette or resolver); `GLAYPAINT_Platform::system_color` overrides the palette for what the painter draws itself.

**Forced colors.** The used color of the background, borders, outline, decorations and highlights is taken from
`gmark_css_computed_forced_color`; text follows `color`, which markup forces already. `GLAYPAINT_Platform::ua_style` gives the user
agent's style of an element (a link's or a button's colors): without it every adjusted color is `CanvasText` or `Canvas`. The
backplate is an option, off by default, because neither browser draws one.

**Highlights.** The caller gives ranges as a text node and UTF-8 byte offsets of its data (`GLAYPAINT_Highlights`); layout maps them
to the line and styles each highlight (`glay_context_highlight_style`). Layers stack, lowest first, `::highlight()` (by priority, then
the order given), grammar error, spelling error, target text, search text (just under the selection, the draft leaving it to the
user agent), selection. All backgrounds are drawn first; then the original's decorations and text on what no layer covers; then each
layer's shadow, decorations and text. A `currentcolor` text color is the color of the next layer below at that glyph, else the
original's. A layer redraws the original's decorations in its own color where that color is its own. The original's shadows stay.
A cell is the glyph's advance by the line box.
In forced colors mode the selection and the target text take their paired default colors (`HighlightText` on `Highlight`,
`MarkText` on `Mark`) from the palette of the environment the style was computed in, whatever the author wrote, unless the highlight
says `forced-color-adjust: none`; the other highlights are forced like an element (`CanvasText` on `Canvas`).

**Widgets.** A box whose `appearance` is not `none` is offered to `GLAYPAINT_Widgets::paint` with the accent color, scheme, forced
colors, print adjustment and border box; a picture it returns replaces the box's background and border. Without a painter, a value
other than `auto` is noted as missing.

A control's size and look are the caller's by design: layout takes the size as replaced content and the painter takes the
picture, so the library carries no toolkit of its own. The harness has a plain one (`tools/pixels/render_forms.h`), on for
web-platform-tests pages and for a case that declares `form-controls`: a user-agent sheet
with their sizes and boxes, and shapes drawn by writing mode and direction. A page it passes shows that
the library places and turns what a caller supplies, not that a control looks or measures as a browser's does.
It also gives a control the parts its own pseudo-elements style (`::placeholder`, `::file-selector-button` and, under
`appearance: none`, the slider's three), as elements of its own in the harness's tree.

**Pages.** A page's result (`glay_context_layout_page()`) is painted as the result of a screen is, and is as
large as its page: the viewport of the environment is not read for it. The canvas covers the page's border box. A page's
own background and borders are refused, and a page without either is drawn.

**Print economy.** With `GLAYPAINT_Options::print_economy`, an element whose `print-color-adjust` is `economy` draws no background,
and the canvas none of the page's.

**Columns.** In vertical and turned text a highlight's cells run down the column and span the run's content area (its ascent and
descent about its baseline, or centered on the central axis for an upright run), as both pinned browsers draw them; a run turned the
other way (`sideways-lr`) advances up the page.

**A highlight's own paints.** A highlight that sets `fill-color`, `stroke-color` or `stroke-width` paints the glyphs it redraws
with them (neither pinned browser applies them; the `-webkit-` text properties are not applicable to a highlight, and are ignored as
both browsers ignore them).

**Selected replaced content.** A range that names a replaced element is washed over its content box, above its picture, in the
highlight's background color (its `color` where the background is transparent) at an alpha of at most 128/255 (css-pseudo-4,
"Replaced Elements"; Firefox's reading, Chromium washes the border box at four fifths).

**Not built.** A tree that cannot style a highlight refuses `highlight-style` (5.6.1). `accent-color` reaches only the widget
painter.

The canvas takes the root's `forced-color-adjust`, not body's: a body that opted out of an adjusted root does not color it
(a root that opted out over an adjusted body is still forced, as both pinned browsers draw it).

**Visited links.** What `:visited` gives is `markup`'s to restrict (Selectors 4 leaves the method to the user agent, and `markup` does what browsers
do): layout's markup tree hands layout, and so the painter, the style an element is drawn with, which differs from the style a program reads in
colors alone. The painter does nothing about visited links.

## 20. Fill and stroke of text, and dynamic range

Neither pinned browser applies CSS Fill and Stroke 3 to HTML text, so it is built from the draft, and `-webkit-text-stroke` is
held to both browsers. A run whose style asks nothing beyond one solid color is drawn as before; otherwise `src/fillstroke.c`
draws the run's fill and stroke as scene fills and strokes of the glyph run, in `paint-order`.

**Which color.** `-webkit-text-fill-color` is the fill unless it says `currentcolor` (its initial value), then `fill-color`.
Where `-webkit-text-stroke-width` is above 0 that stroke is what is drawn and `stroke-*` paint is not read, as both browsers do.
`fill-rule` does not apply to text. Decorations are not filled or stroked by these properties.

**Images.** `fill-image` and `stroke-image` are layered as background images are (the same tiling code), in the area
`fill-origin` / `stroke-origin` names: the nearest element that does not say `match-parent`, else the initial containing block;
`fill-box` is the box of the glyph outlines of that element's in-flow and floated text, `stroke-box` that grown by the stroke's
outset. The area stays with its element: text scrolled or transformed below it moves over the image, as it moves over the
element's background. `fill-break: clone` takes each line's fragment alone, and `slice` the box as it was before it was broken into lines. A layer is painted into a group and cut to the run's shapes, or to
its stroke, by a destination-in group. The fill color is under the images only where the last layer has none or an invalid one.

**Stroke geometry.** The draft's `center`, `inset`, `outset` are the scene's alignments; `inset` ignores the join and the miter
limit. Joins: an omitted first keyword is `crop` and an omitted second `fallback`, and `crop bevel` is the plain bevel
("the minimal amount past the corner necessary to form a convex corner"), so `miter` is the legacy miter that falls back to a
bevel. `miter bevel` and `arcs bevel` are clipped at the limit; `round` is a round join. Percentages of `stroke-width` and the
dashes are of the geometric mean of the viewport's width and height. The strokes of one run are one union.

**Shadows and masks** take the silhouette of the fill and the stroke together (css-text-decor-4: an outer shadow includes the
text stroke).

**Dynamic range.** Every target the painter offers is standard dynamic range, so every value of `dynamic-range-limit` comes to the
same: HDR content is shown within white. A PQ-tagged raster is tone mapped (BT.2390, `GCOL_TRANSFORM_TONE_MAP`), not clipped.

**Color glyphs** take their colors from the font: a stroke or a fill image of the text is not laid over them (Firefox; Chromium
for bitmap glyphs, and it repaints COLR layers in the stroke color). A layer in the text color is in the fill color, so nothing of it
is drawn under a transparent `-webkit-text-fill-color`, stroked or not.

**Synthetic bold and oblique.** The stroke of an emboldened glyph follows the emboldened outline: the band of the stroke about half
the emboldening's width outside the glyph's own outline is taken as differences of strokes of that outline. A stroke of an
oblique glyph under a scale or a turn strokes the sheared outlines through the chain, so the pen takes the chain's shape and
not the slant's.

**Corner dashes and justified dashes** (`stroke-dash-corner`, `stroke-dash-justify`) depend on where an outline's corners and
ends are, so each subpath is stroked on its own with the dash array its segments' lengths give, all opaque into one group of
the paint's alpha. A corner dash is centered on every vertex (inward of the ends of an open subpath) and the pattern starts
afresh between two of them; `justify` scales the dashes, the gaps or both so that a whole number of patterns fills the subpath,
or each segment's space between corner dashes, taking the nearer of stretching and compressing where neither is named and the
gaps where neither dashes nor gaps is (the text leaves that default open).

**Line joins** (`stroke-linejoin`). The scene's joins are the round, the bevel, the miter, the clipped miter and the clipped
arcs. `miter round`, `arcs round` and `arcs fallback` are a beveled stroke with each corner filled over it (`src/join.c`). A
rounded corner is the largest circle that touches both stroke edges and the cut the miter limit makes: the text says "cropped as
for bevel" with "a filled arc tangent to the truncated stroke edges", and this reading makes a limit of 1 the round join, as the
text has it for an omitted first word. `arcs` follows the curvature of the two segments at the vertex, and is a miter where
both are straight. A dashed stroke has a corner only where a dash passes through the vertex.

**The `fill` and `stroke` properties** paint SVG content (section 21) and nothing of a box of HTML, whose text is not touched by them.
The draft makes them shorthands of `fill-color`, `fill-image` and the rest; neither pinned browser does, so that a page that sets
`fill` for its icons keeps its text, and this follows them. The longhands are read as above.

## 21. SVG content, foreignObject and embedded documents

`src/svgdoc.c` draws what is a document inside a box.

**Inline `svg`.** An `svg` element of the SVG namespace in the page is lowered by vector from its markup node (the content
table's `element_node`), at the size of its content box, and clipped to it unless its `overflow` is declared `visible`. The
page's cascade reaches inside it: the painter gives vector, for each element, the computed values of the SVG properties as
`!important` author declarations (vector's `host_style`), the inherited ones also for the outermost element so that they come
from the page's ancestors. The element's own opacity, transform, filter, clip and mask are the box's and are taken off the
outermost element, so that each applies once. Its text is in the page's fonts, `@font-face` rules and all: for each character the painter
asks the layout for the face it would set it in (`glay_context_font_for()`) and gives it to vector with its place on its axes and its rule's
features (`GVEC_Lower_Options::page_font`). `GLAYPAINT_Content::svg_fonts` is for what the layout has no face for, and for SVG images, which the
page's rules do not reach.

**What an `svg` names elsewhere in the page.** An id is of the whole page, and the lowering reads one tree. So an `svg` with an `href` or a `url()`
(of an attribute, or of the page's sheets) of an element outside it is lowered as a copy, with copies of those elements, and of those they
name, in a `defs` before or after its own content as they come in the page: of two elements with one id the first is meant. A copy is styled as its
original is. One that a `use` names inherits from the `use`; a paint server, clip, mask, filter or marker inherits from its original's
ancestors. More than 255 such elements are `GLAYPAINT_ERR_LIMIT`.

**`foreignObject`.** Vector calls back with the element and its rectangle. The content table's `foreign` gives the options of a
layout context whose styled tree is rooted at that element; the rectangle is the containing block
(`glay_context_layout_embedded`), the viewport stays the page's, and the result is painted by a copy of the painter into a
display list of its own. Lengths are truncated to layout's 1/64 px and saturated; only a saturated side is reported back as a
clamp. The content is laid out under the `zoom` the element computes, in a rectangle so much larger, and the picture is scaled
back: the element's rectangle is in its own user units, so an outer `zoom` magnifies it once, with the `svg`, and one on the
element itself does not magnify it. The embedded root has no canvas, no viewport scrollbar and no group of its own: opacity, transform, clip and mask of the
element are vector's. A `foreignObject` inside the content is drawn the same way, to a depth of 16.

**`iframe`.** The content table's `frame` gives a laid out document for the content box's size, at the page's ratio times the
`zoom` the `iframe` is under, which magnifies its document as it does its box; it is painted and clipped the same way. An `object` or
an `embed` is one when the content table's `shows_document` says that it shows a document. A frame may give the bytes of an SVG document
instead of a layout. That is not an SVG image: it is loaded at the content box as its viewport, has its own size there in an `iframe`
and fills the frame of an `object` or an `embed` whatever its `width` and `height` say, as in both pinned browsers, and what it names is asked of `resource`. The scrollbars of a document larger than its frame are not drawn. An `iframe` sized by its content (`frame-sizing`) is sized
before the page is painted, by the caller's two layouts (Ghoti.io Layout's design, "A frame sized by its content"); `frame`
is then asked at the new size and lays the document out with its initial containing block locked
(`GLAY_Environment::lock_icb_height`). The pixel programs do so for the reftests, in `tools/pixels/page.h`.

**The pixels of a framed document.** A page may not read the pixels of a document of another origin that it shows, and a filter
reads pixels: `feDisplacementMap` and `feColorMatrix` make what is painted, or how long painting takes, depend on them. So a
reference filter (a `filter` element named by `url()`, on the frame's element, an ancestor or the root, in SVG, or of what is behind,
through `backdrop-filter`) is not applied to them (Filter Effects 1, "Clickjacking Attacks"). `GLAYPAINT_Frame::same_origin` says
which documents may be read, and is false unless the caller sets it. CSS filter functions are applied. After the lowering,
`shield.c` takes the finished list apart: a group with a reference filter gives it to a new group round each run of what is not the
framed document's, so that the rest of its content is filtered and the frame is painted where it stood, under the same clips and
transforms. A backdrop filter with any of a framed document painted before it is dropped. A group divided so has its filter applied
to each part by itself, and its opacity and blend mode to the whole.

**A frame's color scheme and canvas** (CSS Color Adjust 1, "color-scheme"). `GLAYPAINT_Frame::dark` tells the caller the embedding
element's used color scheme, which is the preferred one of the framed document. Its canvas is transparent where no background
covers it, unless the used scheme of its root element is not the element's, when the content box is first filled with the root
scheme's `Canvas` color. A frame given as SVG bytes is filled the same way, the root's scheme being what `vector` reports, whether
an `iframe`, an `object` or an `embed` shows it (both browsers; an image is never filled). Under forced colors it is not. Where a document is scrolled to (the fragment of its URL, say) is
the caller's, through the view of its layout, as is which of its `content-visibility: auto` boxes are relevant.

**SVG images.** A content picture may be an SVG document's bytes with its natural dimensions. It is lowered at the size it is
drawn at (once per size), so it stays sharp; `GVEC_Load_Options::image` has the root take that size, and scales a root with a size and no
`viewBox` to it, as both pinned browsers do. A border image of one is sliced at its natural size.

**Refused.** content the table does not supply, with the
owner `host`; a document nested past the limit, `limit`; what vector refuses, with its own reason and the owner `vector`.

**URL fragments of SVG images.** The fragment of the URL an SVG image was fetched by (a view, an `svgView(...)` or a `:target`)
goes to `GVEC_Load_Options::fragment`: from the URL for an image a style names, and from `GLAYPAINT_ContentImage::svg_fragment`
for one the caller's content gives.

**Link parameters.** An SVG image is given the values its user passes it (CSS Linked Parameters 1): the element's `link-parameters`,
then the `:~:param(...)` directives of the URL's fragment, then the `param()` modifiers of a `url()`, the last of a name. `markup`
computes them against the style the image is drawn for, and `GVEC_Load_Options::parameters` makes them what `env()` gives in the
image. One that cannot be computed refuses the image (`link-parameters`). Neither pinned browser has them, so the text decides. The
natural size is the content table's, which is not told of them.

**`element(#id)`** (CSS Images 4, and its `-moz-` spelling where markup reads it) paints the named element's subtree into a
picture of its border box and draws that as an image. The painting is the lowering itself with everything outside the subtree
left out and the ancestors' clips opened wide; the element's own transform and its ancestors' effects are not part of it. An id
that names nothing rendered, and an element asked for inside its own painting, draws nothing.


## 22. Web platform reftests

`tools/wpt/fetch.sh` fetches the directories of `tools/wpt/DIRS` from web-platform-tests at the commit of `tools/wpt/COMMIT`
(the files are not tracked), and `make wpt-score` renders every reftest and its reference through this library at 800 by 600
and compares the two, with the test's own `fuzzy` allowance. It compares the painter with itself over two ways of writing one
picture: a pass is not a comparison with a browser.

`DIRS` has three sets, and each has its own score: *painting, boxes and pages*, which was there first, *text, values and style*, the
other directories of `css/` that layout and the painter have to do with, and *SVG*, the directories of `svg/`, whose pages are mostly drawn by the vector library. `LEFT-OUT.tsv` names every directory of `css/`, `mathml/` and
`svg/` whose pages are not scored, and why: a run fails for a directory with pages that is in neither file,
and prints how many reftests the list says are still to be added.

The score itself has no threshold. What fails a run is a change that nobody named: a test that fails, or that the harness could
not draw and has no refusal for (`error`, `crash`, `timeout`), and is in neither of the first two of three files.

* `tools/wpt/triage.tsv` rules the tests that fail for a reason that has been found and stands: the test is at fault, the
  browsers differ, the feature is owed by a named slice.
* `tools/wpt/open.tsv` lists the tests that fail and are neither explained nor repaired, each with a suspected cause or `unsorted`. They
  count as fails.
* `tools/wpt/refused.tsv` lists the tests that are refused or drawn blank. A test in none of the three files passed at the last landing, so a run
  says `lost` of one that passed and now fails, is refused or is blank, and `newly drawn` of one that was refused and fails. A run goes to its end
  and names all of them, those that pass now too, and fails if there is one.

An entry of any of them whose test ends otherwise now is stale and fails the run too, so a repair takes its tests out of the list in the
same commit (`wpt.py --prune RESULTS`), and what passes once is held. `wpt.py --record RESULTS` writes both lists from a run; a test
that is lost it names and leaves out, unless `--lost TEST` says that the loss is accepted.

A print reftest (`-print` before the extension, or under a directory `print`) and its reference are laid out on pages instead, 480 by
288 px with 48 px margins unless their `@page` rules say otherwise, and compared page by page; `reftest-pages` limits the pages.
`make check-wpt-runner`, part of `make test`, plants wrong pictures, pages, page counts, unnamed fails and stale entries and fails
unless each is found.

`make wpt-score WPT_PAGES='css/css-grid css/css-flexbox/x.html'` runs only those tests or directories: the run says that it
is partial and writes `wpt-results-partial.tsv`, and its figures are not the score. New fails and stale entries among them fail it as a
whole run does.

`make wpt-crashtests` draws the suite's crash tests of `WPT_CRASHTESTS` (`mathml`), as they are before any script runs. They have no
picture to compare: a page that crashes, does not end or ends in an unnamed error fails the run, and a refused one is named. Of the 115
under `mathml`, 113 are drawn and 2 are refused for columns that are balanced around a formula.

Measured 2026-12-22 at commit `a3eba6b15a620643949764bbf404896b3cd5f2ce`, which the open list was made from:

| set | reftests | pass | need script | refused by layout | refused by the painter | open |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| painting, boxes and pages | 15505 | 9093 (58.6%) | 1607 | 3573 | 21 | 878 |
| text, values and style | 10572 | 6357 (60.1%) | 2360 | 265 | 3 | 1491 |

What a browser would find on its system is stood for by pinned faces (`tools/pixels/page.h`): Lato for a name no pinned face has, its
bold for a weight over 500, DejaVu Sans Mono for monospace, and STIX Two Math for `math`. After whatever a page names come a Japanese
face of the fetched checkout, the geometric shapes of DejaVu Sans Mono and Noto Sans CJK KR, so that triangles, CJK and Hangul are not
missing glyphs; the generic `system-ui` also has an Arabic face of the checkout. One face serves every language of a script.

The pages are drawn without scrollbars, as in the screenshots a browser's own run compares. A test of `css-scrollbars`, and one whose `help`
is the definition of classic scrollbars, is drawn with scrollbars that take room, and its references with it.

A page with a script is not run (`script`), since there is no script engine here. The pages of `mathml` whose scripts only ask whether the
browser has a feature are drawn as they are: that check draws a red square where the feature is missing and nothing where it is not. The
features it may ask for are listed in `wpt.py`, and a page that asks for another is not run. So is a page whose script only waits
for its fonts. `math`, the generic family, is STIX Two Math.

A `::first-line`'s background is drawn in the box layout gives for it (`GLAY_PAINT_FIRST_LINE`): round the content of the line, as high as
the content area of its font, over floats and under what is on the line. Its images are placed in that box, so in the part on the first line
(CSS Pseudo-Elements 4 ends the box with the line; Chromium does so, and Firefox places them in a box that goes on over the later lines).
It has no border, padding or shadow, whatever its style says: the properties that apply to it are listed, and those are not among them.
Its `opacity`, which is, applies to all that is on the line: the paint list has a group for that (`GLAY_PaintItem::first_line`), whose effect is
the one property alone (`glaypaint__item_effect()`). That group is painted where a stacking context is, so after the lines below it, and the parts of an
inline box that goes on in those are in the list in another order than the box has them: `pieces_make()` puts the ones on the first line first.

## 23. Pages that mix features

The pixel cases and the reftests take one feature at a time. `tools/mixed` makes pages that mix them, and compares them with both pinned
browsers.

`parts.py` makes a page from a seed: headers, paragraphs with a first letter, floats with a shape, grids, flex rows, tables, columns,
formulas, SVG, positioned boxes, sideways text, lists, inline boxes, some inside others, and in print the page and its margin boxes. Each has
drawn values of its own properties and of those that every box takes. A page is a tree of parts, and its HTML is written from that. `mixed.py
pairs` lists every pair of features that the declarations allow (two properties on a part, a part in a part, a part after a part) and that no
page of the first 3000 seeds has. There is none.

`mixed.py run` draws pages here and in the browsers. On the screen it compares the client rectangles of every element that has an id, where
it is given layout's corpus program, and the pictures. In print it compares the pictures of the pages; the browsers' are their PDFs, drawn by
one pinned PDFium. The comparator's `near` holds every pixel to the range of the other picture's pixels within one CSS px of it, both ways round,
widened by 64 levels on a screen and 96 in print, but for 30 pixels in a million and 5, and the ink of each square of 32 pixels to 25 or 40 per
mille of full ink. That lets text and edges be smoothed otherwise, and nothing be moved by two pixels.

A printed page is laid out at the ratio 1 and drawn at two pixels to a CSS px, here (`render`'s `print2`) and from the PDFs. At one pixel PDFium
and shape-cpu smooth small text so differently that the limit had to be wide enough to pass a page number with figures of another form: in Hamlet the
lining figures of ours passed for the old-style ones of Chromium. At two, the pages that are right are off by no pixel or a few, and each of those numbers by 13 or more.

A page is right when it equals one browser. If it equals neither, each part on a screen, and each page of a print, is compared by itself, since the browsers may
part in one place one way and in another the other way. The browsers draw a page that has a formula without hinting (`unhinted.conf`): they make a token as tall as its ink as it is drawn, and here that
is the outline's. What a browser does not have (`parts.LACKS`, checked against `CSS.supports()` in the
run) is cut from the page for it, and ours is drawn again with the same cut.

Two things about Chromium's prints are not differences of a page. It shrinks a print whose content is wider than the page by however
little; the scale is read from the PDF, and such a page counts as `shrunk`. And it lays out in whole px whatever the printer's resolution,
so a printed page is laid out at the ratio 1.

`mixed.py shrink` makes each reported page as small as it goes while it is still reported: parts are taken away or replaced by what they
hold, then properties, then values are made plain. What is left, without its values, names the group, so that one cause is one group.
`mixed.py run --without formula,text-decoration` leaves these parts and properties out of the pages: a frequent fault that is known hides the
others of the pages it is in.

`make check-mixed`, part of `make test`, needs no browser. It fails unless the same seeds make the same bytes, every pair is made, the
shrinker brings planted faults down to the features they need, the pages of `KEPT.tsv` equal the recordings of their browsers, and the
faults planted in those pages, a rounded margin box and figures of another form among them, are seen.

## The tags of elements

`GLAYPAINT_Options::tag` is asked, for each step of the paint order, which number the element drawn there has, and every item of the step carries it (ghoti.io shape-scene, "Tags"). The request names the element and, for text, its text node, so a caller can tell an element's runs of text apart, as before and after a child. This is what a tagged document needs: a structure element's content, told apart from its decoration, and what is an artifact.

- The request names the element (that of the nearest box above, for an anonymous box or a box of text), the pseudo-element (a marker, `::before`, a page margin box), the part (content, decoration, group, page) and whether it is shown again (a repeated table header).
- A clip of an ancestor's overflow is pushed for whatever is first drawn inside it, and takes the tag of the element it is the clip of.
- A picture's items with no tag belong to the instance that draws it. An embedded frame's and an SVG image's items have none.
- Text that waits to be joined with the run after it is drawn first where the tag changes.
- With no callback, the list is as it is without one.

`make check-tags` checks it on whole pages.
