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

**Built:** the painter object, its options, its limits (section 10), its report, and the gates and the pixel harness
(section 11). **Not built:** the lowering itself. Every page is reported as refused, by the name `paint-list`, until the
walker exists, and the strict form fails on it, so the interface cannot be mistaken for a painter that drew nothing
correctly.

## 2. Dependencies

The library reads computed values from `markup` (`GMARK_CSS_Computed_Style`, which layout hands over opaquely; names are
markup's and are never re-spelled), draws glyph runs from `layout-inline`'s line types and `font`, builds paths with
`shape-geometry`, takes colors from `color`, decodes nothing (the caller decodes, section 8) but converts pixels with
`image`, lowers SVG content with `vector`, and takes trigonometry and powers from `math`: `libm` is forbidden (section 9).
`shape-cpu` is a dependency of the tests, tools and examples only. `check-edges` holds every `#include` and every linked
shared object to the manifest.

## 3. Units, snapping and the coordinate chain

Layout speaks 1/64 px; the scene speaks doubles. A layout length becomes a double exactly (a multiple of 1/64). The
scene's target is device pixels: the root map is the scale by the environment's device pixel ratio.

What a browser snaps was measured in both pinned browsers (`tools/pixels/PROBES.md`), and the painter follows it, in
one place: every box edge, border edge and image destination edge is rounded to the nearest device pixel, a half up; the
used border width is drawn as computed (computed `border-width` is already floored to whole device pixels, and layout's
geometry is never snapped: it compares exactly); a text baseline is rounded to a whole device pixel and the pen's
horizontal position is not. These are used-value rules and live here, never in layout.

## 4. Color

The target color space is sRGB. A color the style gives in a space the scene carries is recorded in that space; a color
in a space it does not carry is converted by markup's conversions with CSS Color 4's gamut mapping to the target's
gamut. Neither pinned browser gamut maps (both clip per channel), so out-of-gamut cases are rulings against the text.
Images are converted to the target by `image`'s color transform, so an ICC-tagged raster never reaches the scene
unconverted. A form of color not yet converted is a refusal by name, never a wrong color.

## 5. 3D rendering contexts

The scene's maps are affine, so `perspective` and `preserve-3d` cannot be expressed in them. Layout hands each item's
matrix; the painter does the geometry (depth sort and splitting of the planes of one rendering context, as CSS
Transforms 2 requires and one of the two pinned browsers does) and draws each convex piece through a planar projective
map. Until the scene has that primitive, the 3D half is a refusal by name.

## 6. Where the browsers split

The standing rule: the pinned specification text; otherwise what both pinned browsers show; where they differ and the
text does not decide, a row of `tools/pixels/rulings.tsv` names the case, the reference followed (Chromium by default),
the class applied to it, the evidence and the reason. A ruling is never silent: a recording pair that differs beyond
the envelope and has no ruling is a case that is not counted as correct.

## 7. The drawn-state table

Layout's property ledger says which properties are painted; this library keeps a table of its own, one row per property
with a painting share, each `drawn` or `refused (slice)`. A gate fails when the ledger has an entry the table lacks, when a
row says `drawn` and no pixel case or test names it, and (at exit) when a row is `refused`. The painter reports a property
it does not draw, by name, from the same table.

## 8. Content from the caller

Layout never decodes. The painter asks the caller, per replaced element and per CSS image, for what to draw through a
content table in its options: a decoded raster, a vector document, an already lowered scene picture (a canvas, a video
frame, another painter's output), a nested layout (an `iframe`), or a widget (a form control, drawn by the toolkit's
callback, which gets the used `accent-color`, `color-scheme` and `appearance`). A missing answer is a diagnostic and an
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

## 11. The pixel gate

The corpus is `tools/pixels/cases/<name>.html`, one page per case, written from a section of a pinned specification
(the case names it, and the checker resolves it against the pinned text). A case declares its viewport (default 200 by
200 CSS px), its device pixel ratio (default 1), its scroll state and its oracle. The only fonts are the pinned ones.

**Recording.** `tools/pixels/record.py` runs the pinned browser image with no network, drives each browser through
WebDriver BiDi and photographs the viewport of each case twice; a case whose two recordings differ is refused. The
recordings are committed under `tools/pixels/recorded/` with a manifest of hashes, and `make test` reads them: it never
starts a browser.

**Ours.** `tools/pixels/render.c` builds the same page through markup, layout, the painter and shape-cpu into a
raster; `tools/pixels/compare.c` decodes recordings with the image library, the gate's only reader of PNG, and compares.

**Classes.** A case's class is computed from the two recordings, never chosen: `EXACT` when the browsers are bit-identical
(ours must be too), `ENVELOPE` when they differ within the bound `TOLERANCE` gives (each of our pixels must lie in the
two browsers' range, widened by the tolerance), `TEXTINK` for a real typeface (the ink marks and their coverage mass),
`SPLIT` where a ruling names the reference, and `ANALYTIC` where no browser draws it and an independent reference does.
The tolerances are measured, and `make check-pixels` shows that each planted perturbation of a correct picture (a shift,
a fade, a hue rotation, a grown edge, a transposition, a blank, a wrong size) is refused by the class that should refuse
it.

A blank picture fails unless the case declares it, a missing recording, a skipped case or a failing renderer is a
failure and not a skip, and a case the painter refuses (by name) cannot pass: `make pixel-score` reports each.
