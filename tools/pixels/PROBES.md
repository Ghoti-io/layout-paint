# What the two pinned browsers do, measured

The pixel corpus compares our pictures with Chromium and Firefox. Before any case counts, what each browser does with
the things a painter must decide was measured with pages of its own, photographed through WebDriver BiDi in the image
`PINS` named then (Chromium 156.0.8078.47, Firefox 158.0.1), and read as pixels. The corpus has been recorded again since, in
Chromium 159.0.8154.112 and Firefox 162.0.2, and what that changed is in section 32. This file is those findings and what the
painter and the cases take from them. A number here is a measurement of that pair of browsers, never a rule of a
specification; where a specification says something, the case cites it and the finding says which side it supports.

All values below are device pixels unless marked, and "level" is one step of 255 in a channel.

## 1. Screenshots are reproducible, with the device ratio set the way a display sets it

* Every probe page (anti-aliased text, rounded borders, gradients, blur, a rotation, an opacity group, scrollers) was
  photographed three times with a fresh navigation each, in each browser: bit-identical. A second run of a separate
  browser process gave the same bytes. `record.py` therefore records every case twice and refuses a case whose pictures
  differ.
* Pinned flags: Chromium `--force-color-profile=srgb --disable-lcd-text --font-render-hinting=none` and, per session,
  `--force-device-scale-factor=R`. Firefox `gfx.webrender.software=true`, `gfx.color_management.mode=2`,
  `gfx.color_management.rendering_intent=0` and, per session, `layout.css.devPixelsPerPx=R`. (The pictures are the same
  without the flags, in this image; they are pinned so a different default cannot change them unseen.)
* **The device pixel ratio is the browser's own, not BiDi's `setViewport` override.** With the override Chromium
  leaves layout in CSS pixels and snaps there (a box at 10.3px lands on device pixel 20 at ratio 2, where a display of
  that ratio puts it on 21, and at 1.25 it draws anti-aliased edges), so such a picture is what no one sees. With the real
  setting the two browsers agree exactly on box edges and borders at 1.25 and 2. A session therefore serves the cases
  of one ratio; `record.py` groups them.
* A viewport of W by H CSS px at ratio R must be whole device pixels: at 1.5 a 101 by 77 viewport is 152 by 116 in
  Chromium and 151 by 115 in Firefox. `pixcase.py` refuses such a case.
* Chromium's viewport screenshot excludes the root scroller's own scrollbars (a 130 px viewport with a vertical and a
  horizontal bar gave 115 by 115); Firefox photographs the whole viewport and paints nothing in the gutter. Cases avoid
  root scrollbars (`scrollbar-width: none` on the root, or content that fits).
* The pinned image has no spelling dictionary: nothing is painted for `::spelling-error` or `::grammar-error`
  in either browser, so those cases are `analytic` with the reason.
* Firefox does not paint `backdrop-filter` in this configuration (`CSS.supports` is true, the backdrop is not
  filtered, with software WebRender on or off). Backdrop cases are `chromium`-only with that reason.

## 2. Snapping

* At ratio 1 and 2 both browsers round a box edge to the nearest device pixel, a half going up (`left: 10.5px` at
  ratio 1 starts at 11; width 20.5 gives 21 pixels). Position and size are snapped by edges, not by the box's own width.
  At 1.25 and 2 with the real ratio the same rule applies in device pixels, and both agree.
* Border widths reach painting already snapped: computed `border-width` is floored to whole device pixels, at least
  one for a nonzero width (ratio 1: 0.4 and 1.5 are 1px, 2.5 is 2px; ratio 2: 0.4 is 0.5px, 1.5 stays 1.5px; ratio 1.25:
  1px is 0.8px, 2.5 is 2.4px). Both browsers draw exactly that many device pixels. The painter draws the computed width.
* An image's destination rectangle is snapped the same way as a box (left 10.3 with width 20.4 covers columns 10 to 30):
  both browsers agree, with `pixelated` and with bilinear sampling.
* Text: the baseline is rounded to a whole device pixel (half up: top 10.3 gives the same picture as 10, 10.5 as 11),
  in both. The horizontal pen position is not snapped: Ahem at a quarter-pixel offset has a partly covered first and
  last column (Firefox 63 and 191 of 255, exactly the quarter; Chromium 69 and 192, a few levels off, coverage mass
  399.5 of 400). At integer positions Ahem is exact in both (a full box, mass 400). Lato "H" at 24px at x offsets 10,
  10.25, 10.5, 10.75: the ink box does not change, the edge column's coverage moves by a quarter each step in both.
* A 1px border in a **transformed** box is not snapped alike: under `translate(0.3px, 0)` Chromium anti-aliases it
  (75 and 179 over two columns) and Firefox moves it to a whole pixel; under `scale(1.5)` Chromium has 1 full pixel and a
  half, Firefox two full pixels. A rotation by 45 degrees gives the same pixels in both.
* A rounded corner (radius 10, box at 10 or 10.5): both snap the box first, and the anti-aliased corner differs by up to
  29 levels (Chromium 179, 124, 74, 24 along the first row; Firefox 168, 95, 51, 11).
* `background-repeat: space` with a fractional gap: Chromium anti-aliases the tile edges (a column of 88 at each seam),
  Firefox snaps every tile to whole pixels (gaps of exactly one column). `round` and `repeat` agree.

Consequences. `snap.c` rounds every box edge, border edge and image destination edge to the nearest device pixel, a
half up, and draws the used border width. Text keeps its pen x and rounds its baseline y. Cases at fractional offsets
are `EXACT` for boxes, `ENVELOPE` for corners and for text at a fractional x (δ 6 levels covers both browsers).
Transformed borders at fractional translations and `space` gaps are `SPLIT` with a ruling.

## 3. Text

Covered under snapping. In addition: Ahem is the oracle of position, color, order and clipping at integer baselines;
real faces (Lato, the Roboto subset) are `TEXTINK` (ink box and coverage mass: Lato "H" mass 109.31 Chromium, 109.72
Firefox, 0.4%). Letter-spacing of 0.25px on Ahem accumulates in both: the right edge of the four glyphs leaves a
partial column of 69, 99, 98 and 69 levels of ink (Chromium) or 63, 95, 95 and 63 (Firefox).

Under `font-synthesis-style: oblique-only` an upright face is left as it is for `font-style: italic` and skewed for `oblique`: Firefox does
so, and Chromium takes the value for `auto` and skews both. `none` skews neither in both. The case is `text-synthesis-oblique-only`.

## 4. Color

* **Neither browser gamut maps.** `color(display-p3 1 0 0)`, `oklch(0.7 0.4 30)`, `oklch(0.9 0.35 150)`, `lab(80 -90 80)`
  and `color(srgb 1.2 -0.1 0.5)` are drawn as the per-channel clip of the converted value (`#ff0000`, `#ff0000`,
  `#00ff36`, `#00eb00`, `#ff0080`). CSS Color 4 "CSS Gamut Mapping to an RGB Destination" requires a mapped result
  (the implementation may choose one of three algorithms); so the text and both browsers split, and an exact
  value is not fixed by the text either. The cases for out-of-gamut colors (`gamut-*`) are analytic, against the sRGB colors
  of the draft's binary search with local MINDE, computed outside the library (`#ff0b0c`, `#ff5843`, `#42ff87`, `#00e728`,
  `#ff678d`). In-gamut conversions agree: `lab(50 40 30)` `#bb5846`,
  `oklab(0.6 0.1 0.1)` `#c3602e`, `color(display-p3 0.8 0.4 0.2)` `#db5e1f`, `color(rec2020 0.5 0.3 0.7)` `#9c51c1`,
  `color(prophoto-rgb 0.8 0.4 0.2)` `#ff522f` (this one is out of gamut and clipped) in both, within one level
  (display-p3 gray 0.5: `#7f8080` and `#808080`).
* `color-mix()` in srgb, oklab, oklch (shorter and `longer hue`), hsl, lab, srgb-linear, display-p3, with alpha and with
  `transparent`, and relative colors, give the same pixels in both to within one level. `color-mix(in hsl, red, blue)` is
  magenta; `longer hue` in oklch goes through green.
* A tagged PNG is converted to sRGB by both: an ICC Display P3 profile with gamma 2.2 turns (200, 80, 40) into `#da4303`
  in both; `cHRM` with P3 primaries and `gAMA` 0.45455 likewise `#da4303`; `gAMA` 1.0 (linear) turns 128 gray into
  `#bcbcbc` (Chromium) and `#bababa` (Firefox); an `sRGB` chunk changes nothing. `gAMA` alone changes nothing in either from about 0.432
  to 0.477, within a twentieth of 0.45455, and is applied outside that.
* `light-dark()` and `color-scheme` agree (light for `normal`; dark picks the second argument). The canvas for
  `color-scheme: dark` on the root is `#121212` in Chromium and `#1c1b22` in Firefox: the used UA palette differs.
* Gradients: `in oklab`, `in oklch`, `in srgb-linear`, `in display-p3`, `in lab`, `in hsl` with every hue method agree within
  one level between the browsers at the 5 samples read; transparent stops interpolate premultiplied in both (a
  transparent-to-blue gradient has no gray in it).
* **A translucent color over an opaque one is truncated by both browsers and rounded to nearest by our sink.** Channel 51
  under a 60 percent black is 30 in Chromium and in Firefox (30.6 truncated) and 31 from the sink. `alpha-rounding-sweep`
  measures it over eight alphas and four color pairs: the browsers agree to the bit, ours differs by at most one level, on
  9216 of the 18432 painted pixels. The difference is the sink's (`shape-scene`'s compositing rule), not the painter's; the
  case is ENVELOPE, and other cases that need EXACT use values that blend exactly.
* **Rec. 2020.** The pinned draft gives `rec2020` a gamma of 2.4; both browsers still use the piecewise curve of BT.2020
  (`color(rec2020 0.5 0.3 0.7)` `#9c51c1` against `#8935b6`), so `color-rec2020` is analytic.
* **`palette-mix()`** interpolates entry by entry in Chromium; Firefox draws one of the palettes. Chromium's is the text's
  (`font-palette-mix-*`).
* **Gradients beyond the legacy form.** Firefox draws a repeating `in oklch` gradient's later repetitions differently from
  Chromium, and both approximate a color hint in a named space with a few stops (`gradient-hint-oklab` is analytic). Chromium
  dithers a scrollbar painted from a color of the newer syntax by one level.

## 5. System colors, forced colors, highlights, focus rings

* System colors differ between the browsers (light scheme: `ButtonFace` `#efefef` in Chromium, `#e9e9ed` in Firefox;
  `ActiveText` `#ff0000` and `#ee0000`; `ButtonBorder` black and `#817f84`; `Highlight` and `AccentColor` likewise; dark
  `Canvas` `#121212` and `#1c1b22`, `CanvasText` `#ffffff` and `#fbfbfe`). The palette is therefore an option of the
  painter, and cases that name a system color are `SPLIT`.
* Forced colors: Chromium turns on with `Emulation.setEmulatedMedia` (`forced-colors: active`), Firefox with
  `browser.display.document_color_use = 2`. In both the forcing is in the **computed style**: `color`, `background-color`,
  borders and outline colors become system colors, `box-shadow` and `text-shadow` compute to `none`, a gradient
  `background-image` computes to `none` while a `url()` image is kept, `forced-color-adjust: none` opts out, SVG
  presentation colors are untouched, `opacity` stays. The palettes differ (Chromium `LinkText` `#00009f`, Firefox
  `#0000ee`; a button's face white in Chromium, `#e9e9ed` in Firefox), so forced-colors cases are `SPLIT`
  by palette and `EXACT` where the colors are `Canvas` and `CanvasText`. The backplate was not observable.
* `::selection`: author colors and `background` apply in both (a selected space cell paints the background, the
  glyph the text color); the default selection background is `#3367d1` in Chromium, `#3399ff` in Firefox and the
  selected text white in both. `::highlight()` ranges overlap by priority and, at equal priority, the later registered
  wins, in both. `::target-text` (a text fragment) paints its background and color; its default is `#e9d2fd` in Chromium
  and `#f5cc58` in Firefox. Defaults are `SPLIT`; author-styled highlights are `EXACT` or `ENVELOPE`.
* `outline-style: auto` is UA-defined and differs: Chromium draws a two-pixel ring straddling the border edge (one pixel
  outside, one inside) in near-black (`#101010`, black when unfocused) and honors `outline-color`; Firefox draws a two-pixel
  ring wholly outside in `#0060df` whatever the color says, one pixel further out than Chromium. `outline-offset` and
  a border radius are followed by both. These cases are `SPLIT`.
* `groove` and `ridge` are two bands of whole device pixels in both browsers, at every width, ratio and side. Where the width is odd
  Chromium gives the extra pixel to the upper or left band of a side (the outer one of the top and left sides, the inner one of the
  bottom and right), and in a border with any round corner to the inner band of all four; Firefox to the outer band of all four,
  round or not. A side of one device pixel is drawn in the color itself by both. An outline is drawn as a border, and `double` is the same
  in both.
* `border-shaded-dark`: Chromium lightens a color before it takes its two tones when the color is black or nearly, so that the light tone is lightened
  twice and the dark one once. What decides is the relative luminance (WCAG's), between 0.014443844 (`rgb(32 32 32)` still is) and
  0.01451038, found with 190 colors over all three channels. Firefox does so for black alone.
* Where two sides of a border meet, the pixels on the slanted line between them (probed with 8 pixel red top and bottom, green left and
  right, over blue; all pairs of the eight drawn styles, square and round, opaque, translucent alike and unalike):
  - Chromium, square corner: the mean of the two colors, with none of the blue, for colors of any alpha (`rgb(127 128 0)`; at slopes of 4
    to 8, the shares of the area). Not where both sides are of `double`, `dotted` or `dashed`, nor where the one of them that is less
    transparent is: there each side covers half of the pixel, one drawn over the other, and a quarter of it is blue (`64 128 63`).
  - Chromium, a side with a round corner at either end: always that quarter, also at the side's square end. In a border with any round corner a
    `groove`, `ridge` or `double` side is cut so at both ends, also between two square corners.
  - Which side is over the other, in Chromium: the less transparent; else by style, `double`, `dotted` and `dashed` under the four shaded ones and
    those under `solid`; else the left or right one. With
    two runs of two alike sides (a groove's tones) the left side is over the bottom one and the right side over the top one.
  - Firefox leaves the quarter at every corner, square ones too, except in a border that is solid on all sides, square or round, and the order differs.
* The two bands of a groove or ridge meet in shared pixels along a curve. In Chromium no background shows there: the outer band's tone fills
  the whole width of the side and the inner band is drawn over it.
* Beside a side of no width (or `none`, `hidden`) the curve of a round corner is drawn whole by both, thinning out to nothing along that
  edge, and past the middle of the box when the radius is that long.
* The thin end itself, against the area between the two curves computed by 576 samples a pixel (sides of 4 to 16 px, radii of 60 to
  200 by 30 to 100): the painter is within 9 levels of it, Firefox within 78 and Chromium within 71, whose ink there breaks into spots. Filled
  even-odd with both curves turning one way, the painter was up to 245 levels off, since a pixel that both edges cross sums the two areas.
  Firefox's ink ends where the painter's does, so `border-taper-coverage` follows it.

## 6. Scrollbars

* Default scrollbars are the platform's and differ: Chromium reserves 15px (`clientWidth` 85 of 100) and paints a
  track (`#fcfcfc`), a thumb and arrow buttons; Firefox reserves 12px (88) and paints nothing visible in this
  configuration. `scrollbar-width: thin` is 10px (client 90) in Chromium and 6px (94) in Firefox; `none` reserves
  nothing in both (the picture equals the no-scrollbar one exactly).
* `scrollbar-color: thumb track` paints a solid track in both (`#ffff00` for a yellow track); Chromium keeps its arrow
  buttons in the thumb color. The thumb is inset and its length follows the visible fraction in both.
* `scrollbar-gutter: stable` reserves the same width as a scrollbar (Chromium 85 of 100, Firefox 88) and paints
  nothing with no overflow. A 4px border moves the scrollbar inside the border in both. `::-webkit-scrollbar` works in
  Chromium only. Dark `color-scheme` darkens Chromium's track (`#2c2c2c`) and leaves Firefox's unchanged.

Consequences: only `scrollbar-width: none`, a set `scrollbar-color` with our thickness, and the gutter's layout effect have
a browser oracle, and the thickness is the browser's, so those cases are recorded per engine (one `chromium`, one
`firefox` case each) and the painter takes the thickness from the options as layout does. The default look is `SPLIT`.

* **What neither screenshot shows, and the rest of slice 5.5.1.** The root's own scrollbars are in neither capture, so the
  `scrollbar-root-*` cases are analytic (the render gives the viewport a thickness only in them), with thumb cases whose only ink
  is the thumbs and EXACT twins for the geometry. `scrollbar-gutter: stable` on `overflow: hidden`: Firefox reserves the gutter and
  Chromium does not (the content is laid out across the whole padding box); the text reserves it, so
  `scrollbar-gutter-stable-hidden` is analytic. A box with a `border-radius` and `overflow: scroll`: Chromium draws the bars
  square over the curve (`scrollbar-chromium-radius`, recorded in it only, the curve anti-aliased by the browser) and Firefox
  squares the corner; the text is silent and the painter follows Chromium. `background-attachment: local` agrees between the two
  to the pixel in fourteen cases: the layer is positioned in the scrolling area and clipped to the scrollport.
  Where the scrollbars leave no room for the padding the content box has no size: a layer and a color clipped to it show nothing,
  and a layer of a fixed size at `100% 100%` ends at its corner (`background-attachment-local-no-room-*`). A layer sized by it shows nothing, and
  Firefox then leaves the color out too; the text paints the color below the layers whatever their size, as Chromium does.

## 7. Blur

Measured by the profile across the edge of a half plane against the exact Gaussian, SVG's three-box rule
(`d = floor(σ·3·√(2π)/4 + 0.5)`) and a true box.

* `filter: blur(σ)`: both browsers follow the three-box rule for σ of 2.5 and above (maximum difference 0.4 to 0.5 levels at
  σ 2.5 and 10; the Gaussian differs by up to 2.5) and the exact Gaussian below 2 (σ 1: 6 levels from the Gaussian
  in Chromium, 2 in Firefox, the three-box rule is 150 levels off). The support is the box rule's: a σ of 10 reaches 24
  pixels from the edge in both; σ 1 reaches 2 (Chromium) or 3 (Firefox).
* `box-shadow` and `text-shadow` blur radius B is σ = B/2 in both. Firefox's shadow is the three-box rule (0.4 to 0.5
  levels) like its filter; **Chromium's box shadow is the true Gaussian** (3 levels from it at σ 1, 2.5, 10 and 40;
  4 from the three-box rule at σ 10). `drop-shadow()` takes σ as given and equals `blur()` in both.
* Edge mode: transparent in both. A blurred box whose element edge meets the viewport edge is half-faded at the edge
  (122 at the border pixel), and a blur inside an `overflow: hidden` parent fades at its own edge, not the parent's.
* The profile is the same along both axes.
* `backdrop-filter: blur(6px)` over a hard edge: Chromium blurs the edge across 14 pixels; Firefox does not blur (§1).
  With `opacity: .99` on the filtered element Chromium's backdrop is the element's own group (no blur of the page); a
  filtered parent likewise cuts the backdrop root.

Consequences: blur cases are `ENVELOPE` with δ about 4 levels at the box-shadow edge (the span of two browsers' kernels) and
δ 1 for `filter: blur()`; `shape-scene`'s three-box blur is the Firefox/`filter` kernel and sits within 4 levels of
Chromium's Gaussian shadow.

## 8. Images and gradients

* Enlargement by bilinear sampling is identical in both (a 16 by 1 ramp enlarged by 10: the same 4, 5, 7, 8, 10, 12, 13
  across a step); `image-rendering: pixelated` and `crisp-edges` are nearest neighbour, identical in both; `auto`, `smooth` and `high-quality` are one mode in Chromium and `auto` differs from `smooth` in
  Firefox when reducing (an 8 by 8 checker reduced to 3 by 3: Chromium 127 everywhere in both modes; Firefox `auto`
  127, 128, 129 (an area average), `smooth` 177, 127, 67). Reductions differ by one level on a ramp (9 and 8). So `auto` and
  `smooth` reductions are `ENVELOPE`/`SPLIT`; enlargements and the nearest modes are `EXACT`.
* `image-orientation: flip` alone changed nothing in either browser on a PNG with no EXIF; orientation cases need a tagged
  image.
* Gradient **dithering**: Chromium dithers (a gradient from `rgb(10,10,10)` to `rgb(14,14,14)` interleaves two levels
  in runs of 1 and 3 pixels; a black to white gradient has duplicates and 156 distinct values over 200 pixels); Firefox
  does not (five clean runs, 200 distinct values). Smooth gradients are `ENVELOPE` with δ of one level; flat stops and hard
  stops are `EXACT`. Hard stops, hints, `repeating-*` and fractional stop positions (10.5px) agree to within one level.
* `background-repeat: round` and `repeat` agree exactly; `space` is §2.
* **Layer cases (slice 5.4).** Bilinear enlargement by a factor that is not whole is the same in both browsers and is not
  the scene's: a 8 by 6 image at 40 by 20 differs from ours by up to 17 levels, both browsers climbing in steps of 48 where a
  true ramp steps by 51 (a weight held to sixteenths). It is held as `FILTER` (`TOLERANCE`), the measured delta being in
  `MEASURED-RENDER.tsv`. Where a case needs no filter it asks for `image-rendering: pixelated`, which is exact.
* A pixel whose center is on the edge between two texels of a nearest-neighbor enlargement takes the earlier texel in both
  browsers (8 by 6 at 60 by 40: columns 7 and 52).
* `background-repeat: round` with a tile of fractional length (57/6 or 58/6 px): Firefox samples the continuous pattern and
  covers the pixels the edges round to, as ours does; Chromium differs at the tile edges (up to 86 pixels in a 58 by 43 box).
  Ruled Firefox. `object-fit: cover` with a fractional overflow (66.67 by 40): Chromium's pixels are ours, Firefox's differ at
  the ends of the overflow (75 pixels). Ruled Chromium.
* A fixed background drawn with `image-rendering: pixelated` is still smoothed by Chromium (an 8 by 6 picture at 64 by 48 has blended edges, 1,836 of
  40,000 pixels differ), and not by Firefox. Ruled Firefox: the property names the filter.
* **Color hints** (measured at widths of 1000 and 3900 pixels, hints from 0.1% to 99.99%). CSS Images 3, 3.4.3 gives the
  curve `t^(log 0.5 / log H)`. Both browsers draw nine straight pieces instead, each end of a piece having the curve's own
  color: where `H` is past one half, the ends are at `H*i/13` for `i` = 7..13 and at the two thirds of what follows the
  hint; where it is before one half, at the two thirds of what precedes it and at `H + (1-H)*i/13` for `i` = 0..6. That
  construction is within 0.8 of a level of Chromium and 1 of Firefox, which differ from the curve by up to 116 levels
  (`H` = 99.9%) and 38 (`H` = 10%). The two part only where the hint is within about 1/4096 of the gradient line of one of
  its stops: Chromium then draws a hard stop and Firefox the pieces, and the painter draws the curve. In a named space
  (`in oklab`, `in srgb-linear`, `in hsl`) they part too, and the painter draws the curve there. Firefox paints a
  gradient whose first stop is 2000 pixels or more before a 1000 pixel box all white, with or without a hint.
* **Border images.** `repeat` (the edge tiles centered, cut at the corners), `round` and the two-value forms agree with
  Chromium and not with Firefox, whose centered phase differs by half a tile; `space` agrees with Firefox, Chromium drawing
  the tiles at fractional positions with half-covered edge pixels. Ruled as the cases say. Stretch, `fill`, percentages,
  `auto`, numbers, outsets, overlapping widths, gradient sources and an invalid source agree exactly in both.
* **`object-view-box`, marker images, generated images and `image-animation` (slice 5.4.1).** Only Chromium implements
  `object-view-box` (Firefox draws the whole picture); it draws the picture whole, scaled so that the view box fills the object
  rectangle, and clipped only by the content box, so the part outside the view box shows; the cases are recorded in it. Both
  browsers put a fixed gap after a marker image (Chromium 7px, Firefox 8px) where the text gives a space, and Chromium sets an
  inline picture one pixel lower than Firefox on the line of 20px Ahem, so the `list-style-image-*` cases are analytic, against a
  page of positioned pictures. A `content` of strings and one picture puts the picture at three different places (the text's,
  Chromium's 20px early, Firefox's 16px early): analytic too. `content: url()` on an element agrees exactly, and before a text agrees but for the same pixel of baseline. The clock
  of an animation is the caller's, so the `image-animation-*` cases are analytic: the harness answers each value with a different
  frame of an animated PNG (the cover frame, the first, the second, the third).

## 9. 3D

* Perspective geometry is the textbook one in both: a 100 by 100 box rotated 45 degrees about Y at perspective 400px,
  origin `50% 50%`, `0 0`, `100% 100%` or `25px 75px`, has the same ink box in both (61 to 133 by 45 to 155 for the
  first) and it matches the projection formula to under a pixel.
* **Intersecting planes in one rendering context.** Two planes `rotateY(40deg)` and `rotateY(-40deg)` that cross at the
  centre: Chromium draws the crossing (red left half, blue right half, split at the line of intersection, whichever is
  first in the document); Firefox draws one plane over the other and lets document order decide (blue over red, or
  red over blue after swapping). A flat plane crossed by a plane rotated about X: Chromium splits at the centre line,
  Firefox lets the tilted plane cover the part of the flat one it is behind. CSS Transforms 2 says elements in a 3D
  rendering context "are rendered with intersection", so Chromium follows the text and Firefox does not. Cases
  with intersecting planes are `SPLIT`, reference the text (Chromium's picture).
* `backface-visibility: hidden` draws nothing for a plane facing away (180 and 150 degrees), in both. Flattening by an
  ancestor (`overflow: hidden`, `opacity < 1`, `filter`, `clip-path`, `mix-blend-mode`, `isolation: isolate`) ends the
  rendering context in both: the two planes then render in document order, both browsers equal. `will-change: transform`
  does not flatten.
* Edge anti-aliasing of an Ahem glyph rotated 50 degrees about Y: ink mass 6516 (Chromium) and 6533 (Firefox), 0.26%.

## 10. Dotted and dashed borders and outlines

The two browsers agree on dots only along a straight side; the painter follows Chromium for both styles, and the rulings
for `border-dotted-*`, `border-dashed-*`, `outline-dotted` and `outline-dashed` are `TEXTINK` against Chromium (the marks
agree, the anti-aliasing of a round dot does not: Chromium's dots are about 0.05 px smaller in radius than the area
coverage, so a 4 px dot has 5% less ink, and its diagonal edge is a little fuller). Measured on the recordings of the
cases of that name:

* **Dashes.** A dash is `3w` long under a gap of `2w` for a width under 3 device pixels, and `2w` under `w` from 3 up. The gap is then changed so that a whole number fills the side: of the count that fits and the next one
  up, the one whose gap is nearer the wanted gap (a tie goes to the larger count). A side no longer than two dashes is
  solid. One longer than that, but not by a whole gap, has two dashes and the gap between them, all three shorter in proportion. A dash starts flush at both ends of the side's whole outer length, down the middle of its own band: a 10 px
  dashed side of 120 has 4 dashes under gaps of 13.33, and one of 80 has 3.
* **Dots.** A dot is a disc as wide as the border, the first and the last centered half a width from the side's ends, and
  the wanted distance between centers is two widths; the count of intervals is the one of the two nearest that gives
  the period nearer two widths (110 gives 6 intervals, 18.33 apart; 70 gives 4, 17.5), less 0.01 px. Where the two would be less than a
  width apart there is one dot, at the side's start; where they are just a width apart the side is solid with round ends.
* **Dots of 1 to 3 device pixels** are not discs: they are squares of `w` set on whole pixels (no anti-aliasing), one flush at each end of
  the side's whole outer length and the others `w` apart. The count is the one that fits best, and what the length has over or misses is
  shared by the first and the last gap, the first taking the odd pixel. At 3 px, where that would be 3 px missing (half a period), there is one dot
  fewer instead and the two at the ends are 4 px long. Swept over every length to 120 px at ratios of 1, 1.5 and 2. On a side
  shorter than two widths Chromium's squares reach past the end of the box; the painter fills the side, and no case holds one.
* **Corners.** Sides of the same style and color are not wedged at the corners: both sides run to the corner and the
  corner dot or dash is drawn twice (it has more ink, which confirms it). Sides that differ in style or color meet at
  the miter as any other border.
* **A radius** turns the four sides into one closed line down the middle of the border, laid out as a whole from the end
  of the top-left arc along the top side, clockwise, with the pattern running on across the corners. Measured on 184
  boxes at six times their size (widths 2 to 20, radii 6 to 68, one property changed at a time), which these rules give to the pixel:
  the line is the border edge inset on each side by half of *that side's* width, rounded down to a whole pixel. Its length is
  that of its straight parts and of its corners along chords that are within half a pixel of the curve on each axis, and the
  whole is rounded down; a dash falls where it does along those chords. So a 70 px box, 8 px dashed under a radius of 16, has
  a line of 226 and not 227.4, which is 9 dashes and not 10. The gap is then fitted as on a straight side.
  Round dots are 0.01 px closer than that; dots of 1 to 3 px are not fitted, but are one width apart as far as the line goes.
  The last dash and the first are one, joined where the line starts, which shows where that is a square corner.
* **Sides of unlike colors along a radius** are the same line: with sides of one width it differs from a border of one color
  only in the pixels the miter crosses (Firefox's own layout does not depend on the colors either). A side of another color or width is cut at the miter. Of several widths each side has the dash, the gap and the count of its own width
  along the whole line, and what it draws is cut to the band between the border's two curves: a dash fills the band where it grows
  wider round a corner, and beside a side of no width it thins out with the curve.
* **Some corners round.** A side between two square corners is laid out as one of a square border; the others belong to the closed line. Two sides
  of one color and style are not cut at a square corner, unless one belongs to the closed line and the other does not: the closed line is then cut
  along the diagonal.
* **A radius no more than the border is wide.** The inner edge has a square corner there, and a side between two such corners is laid out as one of
  a square border too, cut by the outer curve (recorded for widths of 1 to 10 px at 1, 1.5 and 2, with one to four such corners).
* **Where the line is not down the middle of the band** (an odd width, unlike widths, or a corner whose inner edge is square), it is stroked 2.2 times
  as wide as the side and cut to the border's area. How such a stroke folds over itself inside a curve tighter than half its width is
  Chromium's own (a radius of 14 by 6 px under a border of 8 px and more: up to 580 pixels of a 160 by 120 px box); the painter draws the stroke's whole
  area there, and no case holds one.
* **A radius in percent** is of the box as laid out, not as moved to whole pixels, in both browsers: a box of 71 px at 1.5 is drawn 107 px wide, half its
  width as a radius is 53.25 px, and the half pixel between the curves is part of the line.
* **A translucent color** is composited once for the whole border: where two dots or dashes overlap (at a corner) the color
  of one shows, not the color twice over (`border-dotted-alpha`, the corner dot has the color of the others); an opaque color
  shows only the double anti-aliasing there. The area `background-clip: border-area` clips to is the same one shape: the
  border's dots, dashes, double stripes and solid bands whatever the border color is (a transparent border still clips
  the background), no side that is `none` or `hidden`, and the whole band for groove, ridge, inset and outset
  (`bg-clip-border-area-styles`, `bg-clip-border-area-dotted`; Firefox 162 clips to it too, and Firefox 158
  did not).
* **Partial borders** (`border-limit`, `border-*-clip`) are drawn by neither pinned browser: a declaration is dropped and
  the whole border is drawn. Their cases are `analytic`, each with a reference page that draws the whole border and masks
  what the property leaves out with boxes in the page color, the way the draft draws its own examples. A border
  whose corners are square or whose cut falls on a straight side matches the reference to the bit; a rounded ring is
  anti-aliased differently by the two browsers (64 levels, 224 pixels apart in every case with a curve), so those
  cases are ruled to Chromium's ring and compared by ink marks. Read from the draft: a stretch is measured along the
  whole side of the border box, from its left or top end; a corner area is the radius box; `corners` and a side keyword draw a
  corner whole, both of its halves; a length reaches into the side from the edge of the corner area, a percentage from the
  corner of the border box. Where the text leaves a point open (the draft is marked not ready for implementation) the
  reading is the one the draft's own examples draw, and each such reading is a case here.
* **Corner shapes** (`corner-*-shape`) are drawn by Chromium 156 and not by Firefox 158, so every case is Chromium's.
  The outline of a box, the edge of a border and the padding edge of an overflow clip all agree with the draft's border
  contour path to the anti-aliasing of the curve (up to about 100 levels on the pixels of an edge, 290 pixels in a case, so
  those cases are TEXTINK; a corner made only of straight lines, a bevel or a notch or a square, is exact when its lines fall on pixel
  corners). Two readings are the draft's and not Chromium's. The inner edge of a bevel is the bevel line moved in along its
  normal by the width (Chromium agrees); a notch or scoop grows by the width about the corner it was cut from. And when two
  opposite concave corners are scaled apart ("opposite corner scale factor"), Chromium 156 stops short of the draft: for scoops
  of 80% on a 160 by 100 box its radii end at 65% of the width where the draft's hulls touch at 70.7% (at 52.5% for
  superellipse(-2), against 59.5%, and 47.5% for notch, against 50%). Chromium's rule was not recovered, so the case
  names a reference page drawn from the draft's scale.
* **Outlines** follow the same layout as the border of the box grown by the offset and the width.
* Firefox places the dots of a straight side where Chromium does and differs in the anti-aliasing of their edge; it
  lays dashes and rounded borders out differently. `MEASURED.tsv` has how far apart the two are per case.

**Shaped corners.** Chromium strokes the middle contour with dashes of the whole path, cut to the border area. Swept
against its pictures (bevel, scoop, notch): the pattern starts with the gap, the stroke is 2.2 times the width, and a dash is
about half a pixel longer than the straight side's (gap as much shorter). Dots need none of this. A dashed *outline* on a
beveled box starts about 2 px further along the contour in Chromium than the same rule gives here (w = 6); the draft gives
no phase, so no outline case is kept.

**Forced colors and the canvas.** Color Adjust 1 propagates the root's `forced-color-adjust` to the viewport and not
body's. With an adjusted root and a body that opted out, Chromium paints the canvas `Canvas` (Firefox keeps body's color);
with a root that opted out and an adjusted body, both paint the canvas forced, which the painter follows.

## 11. The focus ring of `outline-style: auto`

Chromium's ring, measured on `outline-auto*` (Firefox's is in section 5 and is not followed):

* The ring is two CSS pixels wide, in `outline-color` (which `auto` makes `currentcolor`, where the ring of a focused element is
  `#101010`), whatever `outline-width` says: 1 px, 12 px, 0 and `thick` give the same ring. At a device pixel ratio of 2
  it is 4 device pixels wide: every length of the ring scales with the ratio.
* It straddles the border edge (1 px outside, 1 px inside), grown by `outline-offset`. Where every side has a border it is pulled
  in by 1 px, or by the thinnest border if that is less: with a 6 px border the ring lies at 0 to 2 px inside the border edge
  (only the 6 px border is measured; the thinner ones follow from the same reading).
* Under the ring is a white band 1 px wide outside it and reaching in to the middle of it: a ring of a color with alpha is
  seen over white on its outer half and over the box on its inner half. It is white for a light, a gray, a black and a
  translucent ring, on a dark page: it does not follow the ring color.
* The corners are the box's radii at the middle of the ring (its outer edge 1 px more, its inner 1 px less); a box with
  square corners gets 3 px there.

## 12. Text decorations

The two browsers draw a text decoration differently, and CSS Text Decoration 4 leaves the used thickness and position of an
`auto` line to the user agent (2.4.1, 2.5, 2.8.2), so every case of the family is `SPLIT` and follows Chromium. Measured
on Ahem (ascent 0.8 em, descent 0.2 em, `post` underline position -0.133 em, thickness 0.02 em) and Lato, with the text
transparent so that nothing hides a line, and `text-decoration-skip-ink: none` where the glyphs would interrupt it:

* **Thickness `auto`.** Chromium: the font size over ten truncated to whole pixels, at least one (a 19 px font draws one row,
  20 to 29 two, 30 to 39 three). Firefox: the face's `post` thickness, at least one row.
* **Underline.** Chromium puts its top edge one gap below the baseline, the gap being half the thickness rounded up
  (computed from the thickness before it is truncated: a 21 px font draws two rows at gap 2, a 20 px one two rows at gap 1),
  at least a pixel; `text-underline-offset` replaces the gap, so `4px` puts it four pixels below the baseline and `-3px`
  three above. `from-font` puts it at the face's underline position (2.66 px at 20 px, drawn from row 3), the offset added.
  `under` puts it below the descent, the gap added to the offset. Firefox draws one row at the `post` position, the gap
  absent, so its underline is one to two rows lower.
* **Overline.** Chromium's bottom edge is the top of the ascent; Firefox's top edge is.
* **Line-through.** Chromium's middle is a third of the ascent above the baseline, its top edge the middle less half the
  thickness, rounded to a row. Firefox's is the face's OS/2 strikeout position.
* **Rows.** An explicit thickness is rounded to whole rows (1.5px is two, 2.5px three, 0.5px one), and the gap, the middle and the
  wave are taken of the rounded one: 2.3px stands where 2px does (Lato at 17 and 20 px, thirteen thicknesses, three ratios). A
  thickness from the font is truncated as `auto` is, and like it places the line by what it was before; both browsers snap the
  line's edges to device pixels at a device ratio of 1.
* **Double.** The second line is one pixel clear of the first and further from the text: below an underline or a
  line-through. It is the unrounded thickness and a pixel away, a line-through's cut to whole pixels: at 17 px (`auto` 1.7) the
  underlines begin on rows 1 and 4 below the baseline, and the line-throughs two rows apart.
* **Dotted and dashed.** Under four pixels thick a dotted line is square dots, as long as it is thick with as much between,
  from the line's start. From four pixels it is round dots. A dashed line is dashes of three thicknesses with a gap of two
  (under three pixels thick) or of two with a gap of one, by the rounded thickness; the marks are as wide across the line as the
  unrounded one, about the whole pixel at or above the line's middle, or half a pixel below that where the thickness rounds to an odd
  number (at 17 px two rows at 85%). Both are laid in the nearest whole number of dashes that fit, the gaps
  stretched or shrunk until the first dash begins and the last ends at the line's ends, each cut down to a whole device pixel: a
  line from 10.75 to 179.2 is laid from 10 to 179 (Chromium, Lato at 30 px, four starts and two lengths a quarter and a third
  of a pixel apart, ratios 1 and 2, `ltr` and `rtl`). In a column Chromium's ends move by a rule that was not found; ours are the line's own.
* **Wavy.** A sine-like curve starting at the line's start going down, its period about four thicknesses plus three pixels,
  its swing about a thickness either way of a centre line a thickness and a pixel below where a straight underline would be. An
  overline's is nearer the over side by twice the thickness and two pixels, a line-through's by half that, in both browsers, as in
  a column (section 20).
  The shape is anti-aliased, so those cases are `TEXTINK`: the mark's box and mass, not its rows.

Skip-ink keeps the line's own thickness clear on either side of a glyph, and Chromium ends the pieces on whole device pixels, rounded to
the nearest: measured on Ahem's `p`, a rectangle under the baseline, at ten positions a tenth of a pixel apart, 2, 5 and 14px thick.
Beside a curve the ends can be a pixel from ours, so the cases with a `g` are `TEXTINK`.

The distance skip-ink keeps clear of a glyph grows with the thickness and stops: at a ratio of 1 both browsers leave the same gap from
13px up (measured at 1 to 30px). At a ratio of 2 Chromium stops at 13 device pixels and Firefox at 13 CSS pixels, and the cases
`text-decoration-skip-ink-thick*` follow Chromium.

## 13. Groups: opacity, isolation and blending

Measured in the pinned image (Chromium 156.0.8078.47, Firefox 158.0.1) by a probe that drew each case in both browsers.
Both browsers support `mix-blend-mode` with all sixteen modes and `plus-lighter`, `isolation`, `background-blend-mode` and
`opacity`. Neither supports the unprefixed `cross-fade()` (`CSS.supports` is false); Chromium alone draws `-webkit-cross-fade`,
whose 50% mix of two flat colors is their average.

* **An alpha is a level of 255, to the nearest, ties to even.** `opacity` and `rgba()` alike are held as `k = round(255 a)`: an
  opacity below 0.002 has no effect, and 0.996 to 0.998 is `k = 254`. Over a backdrop `d`, a source `s` of level `k` gives per
  channel `round(s*k/255) + d - ((d*k + 255) >> 8)` in Chromium's `opacity` and `rgba()` and in Firefox's `rgba()`: no mismatch
  in 12288 sampled (s, d, k) triples. Firefox's `opacity` is another near formula (3975 mismatches under this one) and agrees with
  Chromium's to within a level. The exact result rounded to nearest differs from the formula by one level in about 35% of the
  triples (minus one in 29.6%, plus one in 5.5%) and never by more; two nested composites, a blend and a plus add their own.
  Our painter quantizes an alpha the same way (`style.c`); the scene rounds each composite to nearest, which is **the rounding
  ruling**: the sink is not this library's, the bound is one level for a single composite, and a case whose two recordings agree
  and whose picture is one level off them is a ruling of the class `ENVELOPE` (design.md, section 15). The largest difference of any
  case of the family is one level (`MEASURED-RENDER.tsv`); the cases with three or more composites use channels and weights whose
  products are whole, so that the truncation and the rounding agree and the case measures the weights.
* **Which contexts isolate** (a blending child sees only the context's own content): a positioned box with a `z-index`, a flex or
  grid item with one, `opacity` below 1, `isolation: isolate`, `will-change` of opacity, transform, filter, isolation, position
  or z-index, a transform or `translate`, `rotate`, `scale`, `perspective`, `filter`, `backdrop-filter`, `clip-path`, `mask-image`,
  `contain: paint` and `layout`, `position: fixed` and `sticky`, `transform-style: preserve-3d`, `content-visibility: auto`,
  `view-transition-name`, and the element's own `mix-blend-mode`. These do not: a plain box, `position: relative` with no
  `z-index`, `overflow: hidden` with or without a radius, `backface-visibility: hidden` without 3D, `container-type`, and
  `offset-path`. The last two are stacking contexts in the text of their drafts and are not in either browser (a case of ours would
  be asserted against the text and recorded for neither, so none is written). A blend through a plain parent reaches the nearest
  isolating ancestor's content.
* **The root.** The root element's group holds the canvas: `html { opacity: .5; background: #40c0ff }` is Chromium's canvas at half
  opacity over white (`#9edfff`) and Firefox's canvas at full strength; `html { mix-blend-mode: multiply }` leaves Chromium's canvas
  alone and blends its box with the white page, and Firefox blends the box with the canvas it painted. The text says the first
  (compositing-1, "pagebackdrop"), Chromium does it, and the cases follow Chromium (rulings). A body's opacity over a root that has a
  background of its own is `#a0a09f` in Chromium and `#a09f9e` in Firefox: the same within a level.
* **What a blend sees.** An element that blends where nothing is painted under it is drawn as it is (`difference` of `#4080ff` with an
  empty root is `#4080ff`, not the `#bf7f00` of white), and the group it is in is what it blends with: neither browser blends with a
  white page. The same holds on the canvas: a layer with a blend mode over no canvas color is the layer as it is (`#ff8040`), and
  over a translucent canvas color the general formula for a backdrop that is not opaque applies (a multiply layer of `#ff8040` over
  `rgba(32, 96, 208, .5)` is `#8f583a` once flattened over white). (A first reading of the page as white came from a harness whose own
  root color was white.)
* **The sixteen modes** against the formulas of the text rounded to nearest, opaque over opaque: `multiply`, `overlay`, `hard-light`,
  `exclusion`, `color` and `luminosity` are one level off in some colors, the others exact; with a source of alpha 0.25 `difference` and `hue` reach
  two. The two browsers differ from each other in places (`exclusion`, `color-burn`, `luminosity`) by a level, which is what the
  `ENVELOPE` class holds ours to. `plus-lighter` is exact.
* **`background-blend-mode`.** The layers blend with the layers under them and the element's own background color, never with the
  page (`#804020` for a `#808080` color and a `#ff8040` multiply layer; with no color the layer stays `#ff8040`). A list repeats
  over the layers (three layers, two modes: multiply, screen, multiply) and the modes past the last layer are ignored. Each layer is
  clipped by its own `background-clip` before it blends, so where a layer reaches past the color it blends with nothing. The border is
  drawn over the group and is not blended. A background that went to the canvas blends on it, for the root and for the body.
  `plus-lighter` is not accepted here by Chromium and is by Firefox.
* **`cross-fade()`** is therefore an analytic case with a reference page: layers of isolated `plus-lighter` groups, each with its
  weight as opacity, which both browsers draw. The weights follow css-images-4 "Normalize mix percentages": omitted percentages share
  what the given ones leave, a sum over 100% is scaled to 100%, one under it leaves the rest transparent.

## 14. Shadows and filters

Measured with a page of its own for each point (the probe is kept with the other 2026 probes, `2026-12-15-paint-shadows`), and
by the distances `compare distance` gives between the two recordings of a case.

* **The `box-shadow` longhands are implemented by neither browser**: a page that sets `box-shadow-offset`, `-color`, `-blur` and
  `-spread` has no shadow in Chromium and none in Firefox. `box-shadow-longhands` is therefore an analytic case whose reference
  page writes the same list with the `box-shadow` shorthand.
* **A spread larger than the radius**: the draft's outset-adjusted border radius gives a 2px radius under a 40px spread a radius
  of about 1px, and the sum of the two would be 42px. Chromium follows the draft (a nearly square corner), Firefox grows the
  radius by the sum (a circle). `box-shadow-radius-spread-small` follows Chromium and the draft (`rulings.tsv`). Where the radius is
  at least the spread the two agree (the radius plus the spread).
* **`corner-shape` shapes a shadow in Chromium**; Firefox 158 has no `corner-shape`, so its shadow is the plain rounded one. Those
  cases are Chromium only.
* **`backdrop-filter` is painted by Chromium and not by Firefox** (section 7 found the same for a blur): the backdrop cases are
  Chromium only. `backdrop-filter` with a `blur()` blurs with the edge of the border box mirrored (filter-effects-2, "Filtering and
  Clipping"), which the scene's blur cannot do, so a backdrop blur is a refusal (owner 5.9.1) and its case is pending. An element's
  `opacity` weighs the filtered backdrop against the plain one (`backdrop-filter-opacity`), as the draft says.
* **Blur kernels** (section 7) carry over to the cases: `filter: blur()` and `drop-shadow()` agree to the bit between the browsers, and
  ours is at most 2 levels from them (the class `BLUR` of `TOLERANCE`); a box shadow's blur is Chromium's Gaussian and Firefox's
  three-box rule, which differ by up to 18 levels in the cases here, and ours lies between them (`BLUR` against the range of the two).
  A blur radius of 2px (σ 1) differs too much between the kernels for a pixel class, and is held to the marks (`TEXTINK`), as is a
  blurred rounded shadow, where the two engines' anti-aliasing of the curve adds to it.
* **A viewport of 65 by 50 CSS px at a ratio of two** was photographed by Chromium as 100 by 70 device pixels instead of 130 by 100
  (60 by 40 as 90 by 50): a small window has a minimum size, so the cases at a ratio of two are 100 CSS px wide or more.
* `contrast()` and `opacity()` are applied by both browsers in eight bits, and agree; the scene rounds to nearest where they
  truncate, one level on a flat color (`filter-contrast`, `filter-opacity-with-opacity`, `ENVELOPE`).

## 15. Transforms: 2D, the offset transform and `backface-visibility`

Probed on the pinned Chromium and Firefox with the cases `transform-*`, `backface-*` and `offset-*`.

* **A transformed root does not move the canvas.** A root with `transform: rotate(10deg)` and a background image: in both browsers
  the image is not turned, it sits in the viewport, positioned against the root's box where it is without the transformation
  (`transform-root-canvas-image`). The color is the viewport's. The root's own border and its descendants are turned. A transformed
  `body` whose background went to the canvas turns its content and not the canvas (`transform-body-canvas`).
* **Slanted edges.** Where the two browsers draw the same pixels (a matrix, the individual properties in their order, a rotated
  root), the scene's anti-aliasing of a slanted edge differs from theirs by up to 27 levels on edge pixels and not elsewhere; the
  class `TEXTINK` holds that to the same ink and mass, and its ruling is honored for a case the browsers do not split (the rulings
  of `transform-matrix`, `transform-individual-order`, `transform-root-canvas`, `transform-3d-matrix3d`).
* **Text.** The baseline is rounded to a whole device pixel where it lands: a box moved by `translate(0.5px, 0.5px)` has its text one
  pixel lower and its pen half a pixel to the right, in both browsers (`transform-text-fraction`; ours drew half coverage on the row
  above before the baseline was rounded in device space). Glyphs of Ahem that abut each other under a turn show a faint seam in both
  browsers (the glyphs are composited one after the other) and have none in the scene, so cases of turned text use `letter-spacing`.
  A real face under a scale or a turn is not asserted: the rows a hinted outline takes (a capital's top row is full in Chromium,
  a quarter covered in ours) and the coverage of its edges differ in ways that no class of the gate holds.
* **`transform-box: stroke-box`.** The text makes it the border box for a box with a CSS layout box, and Chromium does; Firefox 158
  turns the box about another point (`transform-box-stroke`, a Chromium-only case; `transform-box-reference` holds the other
  keywords, on which the browsers agree).
* **Dashed and dotted borders** differ between the browsers as unturned ones do (section 10); the painter follows Chromium, and
  the cases are named `border-dashed-transform` and `border-dotted-transform` to take those rulings.
* **Motion path.** `offset-path: path()` starts the path at the box's own place in both browsers, and layout puts it at the
  reference box's origin; the cases keep every box at `left: 0; top: 0` of its containing block and differ in the paths.
  `ray()` is drawn by Chromium and not by Firefox 158, which draws neither box (`offset-path-ray`, a Chromium-only case).
* **`backface-visibility: hidden`** draws nothing of a box whose back faces the viewer, with its descendants flattened into it, in
  both browsers; a mirror (`scaleX(-1)`) is not a back; `opacity`, a blend mode and a clip do not bring it back
  (`backface-hidden-opacity`); a child is judged by its own matrix in a flat parent that is turned (`backface-hidden-parent-turned`).
  The sign that both apply is that of the plane's normal through the inverse of the matrix, not of the third diagonal entry.

## 16. List markers

Measured with `list-marker-*` pages in Ahem (the boxes of its glyphs show the marker's text to the pixel) and in Lato.

* **Text markers agree to the pixel.** `decimal`, `decimal-leading-zero`, the roman and alphabetic styles, a string,
  `::marker` with `content` (strings, `counter(list-item)`, `none`, `normal`), `color`, a smaller font, `white-space`,
  `@counter-style` in every system (cyclic, fixed, symbolic, alphabetic, numeric, additive, extends) with prefix, suffix,
  pad, negative, range and fallback, `symbols()`, `ol start`, `reversed`, `li value`, `counter-set` and `counter-increment`
  on `list-item`, a nested list, `direction: rtl`, an inside marker and a marker image in `content` are the same boxes in
  Chromium and Firefox in Ahem, at ratio 1 and 2, and in ours. In Lato the glyphs differ by anti-aliasing only.
* **`disc`, `circle` and `square` are not the characters.** Both browsers draw a shape of their own. In Lato at 20px in a 30px
  line the disc's ink is 7 by 7 (Chromium, columns 160 to 166, rows 13 to 19), 7 by 8 (Firefox, 162 to 168, rows 13 to 20) and
  8 by 8 from the glyph U+2022 (ours, 162 to 169), and an inside marker puts the item's text 28px (Chromium), 20px (Firefox)
  and 17px (the glyph and a space) from the marker's left edge. In Ahem the shapes are small and the characters are full
  boxes. CSS Counter Styles 3 says "similar to" the character, so the cases for these are analytic: the reference page is the
  characters and a space in Lato.
* **A marker with its own line height shares its line differently.** A `::marker` whose font is smaller than the item's, with the
  item's fixed `line-height`, makes the first line 3px taller in Firefox, and in layout, where the marker's half-leading puts
  its descent 3px below the text's, and leaves it alone in Chromium. A marker larger than the item's text gives the same
  picture in both. CSS Lists 3 section 3.5 says the effect is not defined.

## 17. `background-clip: text`

Measured with `background-clip-text*` pages in Ahem, a gradient under transparent text, which makes the geometry visible.

* **Agreed:** the text of the box and of in-flow descendants (a span, a block, a relatively positioned box), whatever the text color;
  a `text-shadow` is drawn as usual and is not part of the cut; several layers each in their own clip; the color cut as the
  last layer is; an inline box cutting its own background to its own text; the root's and the body's, which reach the canvas
  and fill it whole.
* **Decorations and emphasis marks:** Chromium includes the underline, the line-through and the emphasis marks in the geometry,
  as CSS Backgrounds 4 says; Firefox draws the background under the glyphs only.
* **The border ring:** Chromium cuts to the border box and the text, so a translucent border shows no background under it;
  Firefox shows the background under the ring.
* **An absolutely positioned descendant:** Chromium includes its text; Firefox does not, as the text says (in-flow and floated).
* **A transformed descendant:** Firefox carries the cut with the descendant, Chromium cuts to where it would be untransformed.
* **A descendant with `opacity: .5`:** Chromium's background is whole, Firefox's is thinned by the opacity.
* **Floated descendants:** Chromium includes their text, as the text says (in-flow and floated); Firefox leaves it out, at any depth
  (`background-clip-text-floats`). A float that cuts its own background to its own text is alike in both.
* **A list of clips longer than the layers** (`text, padding-box` over one gradient and a color): Chromium takes the first for
  the gradient and the color's clip from the list cut to the layers (so `text`); Firefox cuts to the text the layers below
  as well.

## 18. The size of emphasis marks

Measured with `mk-em` pages (Ahem string marks, Lato at 16 to 40px) and kept as `text-emphasis-size`.

* **Half the font size, to the pixel.** CSS Text Decoration 4 scales the marks "down 50%", and a string mark in Ahem (a square the
  size of the em) is 10px at a 20px font and 15px at 30px in Chromium, Firefox and ours, over and under the text, when the line
  has room for it. Lato's `dot` marks (U+2022, U+25E6) agree in size in the three at 20px and 40px.
* **Where the font lacks the mark, the size is the fallback font's.** Lato has no U+25CF, U+25CB (or the triangle, double circle and
  sesame), so `filled` and `open` alone, which mean the circle, are drawn from whatever font each browser falls back to: at 24px
  Chromium's mark is 4px across and Firefox's 6px (ours 6px). The text lets the user agent choose the font for the marks or
  synthesize them, so there is no size to hold the case to; it uses marks the font has.
* **Where the mark stands on a line with no room** (a fixed `line-height` that leaves less leading than the mark is tall) differs:
  Chromium puts it over the text's first rows, Firefox and ours above the line. That and the place of a mark over a font whose
  metrics are not Ahem's is the annotation ascent (section 13.2 of the design).

## 19. Color fonts and `font-palette`

Measured with `font-palette-*` and `colrv1-*` pages in Chromium 156 and Firefox 158, in the palette test font (COLR v0, sixteen CPAL
palettes, three of them flagged for light and dark backgrounds) and Google's COLR v1 test glyphs (`tools/fonts/FONTS`).

* **Agreed, and equal to ours bit for bit (`EXACT`):** the `normal`, `light` and `dark` keywords (a font with no palette flagged for a
  background uses palette 0); `@font-palette-values` with `base-palette` by number, by `light` and `dark`, and a number past the font's
  palettes (the default palette); `override-colors` with named, hex, functional and translucent colors, an index past the palette
  (ignored) and a repeated index (the last wins); a rule naming another family, a rule for a family list that holds the font, an
  unnamed palette, and the last of two rules of one name; inheritance of the property; a text shadow of a color glyph (its silhouette
  in the shadow color); a color glyph at a device pixel ratio of 2. A rotated and a scaled one agree but for anti-aliasing (`TEXTINK`).
* **A group's alpha** over a color glyph (`opacity`) is rounded as in section 13: both browsers truncate, the scene rounds to nearest, a
  level apart (ruling `font-palette-opacity`).
* **A paint graph that names itself** (a `PaintColrGlyph` cycle) is drawn as nothing by both browsers. A glyph the font's table does not
  describe is its plain outline in the text color.
* **COLR v1 gradients, transforms and composites:** Chromium and ours differ only at the edges of a layer and in a gradient's stops by
  a few levels; Firefox draws the stops of a gradient and the edge of a layer up to 134 levels from Chromium's. The format fixes neither,
  so ours follows Chromium (rulings `colrv1-*`, class `TEXTINK`, which holds the ink and its mass). Every extend mode, every sweep,
  every transform and every Porter-Duff and blend mode of the test font is in a case.
* **A radius taken below zero** by a variation: where the first radius is negative, Chromium draws a ring of its own at the
  limit and Firefox does not (ours follows Firefox); where the second is, the first color pads outward, which Chromium
  paints and Firefox leaves unpainted (ours follows Chromium). A variation that makes a color stop's alpha negative is in
  no case.
* **Picture glyphs** (`CBDT`, `sbix`): the strike is the smallest at least as large as the size, its picture's top stands
  on a whole device pixel. Chromium resamples by its own filter, so the cases hold the ink (`TEXTINK`). Firefox draws no
  `sbix` glyph of the test font and will not load the `CBDT` subset.
* **`palette-mix()` and a wide-gamut `override-colors` color** are converted as any other color (section 4).

## 20. Text decorations of columns

Probed 2026-12-15 in the pinned Chromium and Firefox, on Ahem (ascent 0.8 em, descent 0.2 em) and Lato (hhea 1974/-426, typo
1610/-390, upem 2000), at sizes 12 to 48, line heights `normal`, 1.5 and two lines, in `vertical-rl`, `vertical-lr`,
`sideways-rl`, `sideways-lr`, with `text-orientation` mixed, upright and sideways; 645 configurations compared by the columns' and
rows' coverage. The cases are `text-decoration-vertical-{lines,position,styles,dotted,lato,skip-ink}`.

* **The lines are the horizontal geometry turned a quarter** (frame: `u` along the reading direction, `v` across toward the under
  side, the baseline at `v` = 0; a column of `vertical-rl`, `vertical-lr` and `sideways-rl` has the over side on the right, a
  `sideways-lr` column on the left). Thickness `auto` is the font size over ten, truncated, a whole pixel at least, as in a row.
  Chromium draws the lines that thick and Firefox one pixel at the font's post metrics, so the cases are SPLIT and follow Chromium.
* **The baseline of a column.** A turned run's glyph origin is on it; an upright run stands on the line's central axis and its
  alphabetic baseline lies half the difference of the rounded ascent and descent toward the under side of the axis. The pinned
  Chromium floors the half-leading above the text (Blink's `FontHeight` adds `floor(half_leading)` to the ascent), so the
  distance from the over edge of the line box to the baseline is the rounded ascent and that floor.
* **Overline and line-through** are the row's formulas about that baseline (the overline's edge at the ascent, the line-through's
  middle a third of the ascent over it), in every mode but one: in `vertical-rl` and `vertical-lr` the overline stands one pixel
  further out than the row's at some sizes (Lato 12, 16, 24, 48 and Ahem 13 of those measured; 20, 30 and 40 agree), and the cause
  is not found; the cases keep to sizes where it agrees. This is a measured difference, not a refusal.
* **Underline `auto` and `under`.** `sideways-rl` and `sideways-lr`: `auto` is the row's gap below the baseline; `under` is
  `floor(typographic descent) + 1` below it, whatever the thickness, the typographic descent being OS/2 `sTypoDescender` (hhea
  where there is none): it fits all seven Lato sizes (0.195 em) and Ahem where hhea, win and em-scaled readings fail. `vertical-rl`
  and `vertical-lr`: `auto` is `under`, and the line stands off the edge of the em box, a square of the font size about the
  central baseline, by `floor(edge) + 1`. CSS Text Decoration 4 leaves `auto` to the user agent ("at or under the alphabetic
  baseline") and puts `under` under the em box. `left` and `right` in the vertical modes choose the side (`right` puts the
  underline on the over side and the overline on the under side); the sideways modes ignore them. `text-orientation: sideways`
  in `vertical-rl` places the lines by the alphabetic baseline like `sideways-rl`.
* **The side an automatic underline is on** goes by the language: right for `ja` and `ko` with any region, left for `zh`, `ii`,
  `en` and no language, in both browsers, and a side the property names is taken in all of them. They differ on `mn` and `ja-Latn`
  (Firefox right, Chromium left), on `en-Hrkt` (the other way round), and on whose language it is where an element inside the
  decorating box has another: the decorating box's in Firefox, the text's in Chromium. The user agent sheet that CSS Text
  Decoration 4 gives sets `right` by `[lang|=...]` on the box, for `ja`, `mn` and `ko`, and that is followed. `under` and
  `from-font` alone name no side. The case is `text-decoration-vertical-language`.
* **Dotted and dashed** lines stand as a row's do, about a whole pixel (section 12). At 20 px that puts a line-through of an even
  thickness one pixel nearer the over side than the solid one.
* **Skip-ink** is applied in columns by Chromium and not by Firefox. The pieces keep the thickness clear of the ink and end on whole device rows,
  rounded to the nearest, as a row's do on whole columns (section 12).
* **Wavy** lines in a column stand away from the row's geometry turned, by an amount that grows with the thickness and with the
  line's distance from the underline: at two pixels thick the line-through three pixels and the overline six toward the over
  side (at one pixel: one and three; at three: four and eight). The rule is not found, so the painter refuses a wavy line in a
  column (owner 5.3.2); the spelling and grammar errors are wavy lines and are refused there too.
* **`text-combine-upright`** composes digits into one horizontal box whose lines Chromium places three to four pixels off the
  column's on a box of a scaled size; refused (owner 5.3.2). A **span of another size** inside a decorated column puts the lines
  of its stretch at fractional offsets in Chromium (anti-aliased half rows); ours draws them whole and the difference is under a
  pixel, so it is left as measured.
* **Upright Lato**: the column's length for a run of upright Latin glyphs differs from Chromium's by a pixel or two in layout
  (the text, not the line, and not this section's to settle); the cases use Ahem for upright text.

* **A wave over or through a column** stands nearer the over side than a row turned a quarter would, in both browsers: by
  twice the thickness and two pixels for the overline (and a pixel and a half under 2px), half that for the line-through.
  An underline is where the turned row puts it.
* **A line through an upright composition** runs straight in Firefox; Chromium moves it with the composition's baseline
  and stands the composition off the column's axis. Ours follows Firefox. A composition too wide for the em is narrowed
  across the column only.

## 21. `clip-path`, `mask` and `border-shape`

Measured with `clip-path-*`, `mask-*` and `border-shape-*` pages in Chromium 156 and Firefox 158.

* **Agreed:** `inset()` with radii, `circle()`, `ellipse()`, `polygon()` with either fill rule, `path()`, `shape()`, `rect()`,
  `xywh()`, every geometry box (`margin-box` for a box whose margins are pixels), a lone box keyword, `clip: rect()` on a
  positioned box, and an invalid shape (no clip) are the same pictures in both, and in ours but for anti-aliasing of slanted
  edges (class `TEXTINK`). A clip is applied after the filter and before the mask and the opacity, and clips what is below it
  in the box, as css-masking-1 "Order of Operations" says. `mask-image` of a gradient or a raster, `mask-mode`, `mask-repeat`,
  `mask-position`, `mask-size`, `mask-origin`, `mask-clip` (including `no-clip`), `mask-composite` of every operator and the
  `-webkit-mask-*` aliases are the same in both.
* **`mask-image: none, <gradient>`:** Chromium draws the box as the gradient masks it, since `none` is a layer of transparent
  black and adds nothing to the layer above; Firefox draws nothing. Ours follows the text and Chromium (ruling
  `mask-image-gradients`).
* **A mask image that fails to load** is a transparent black layer, and the box is hidden, in both browsers.
* **`<radial-size>`** is one or two lengths or one or two extent keywords, never a keyword with a length, so
  `ellipse(farthest-side 20px)` is invalid and clips nothing, in both browsers and in markup.
* **`mask-border` and `mask-border-source`, unprefixed:** neither browser draws them. Chromium draws `-webkit-mask-box-image` and its
  longhands; Firefox 158 does not. Cases for the unprefixed properties are analytic:
  their reference page is the same picture drawn by Chromium's `-webkit-` longhands with `fill`, which is where the legacy
  property's middle is the image's (the unprefixed one fills the middle with opaque white unless `fill` is given, css-masking-1
  "mask-border-slice"). A mask border is applied after the mask layers, to the box they have already masked.
* **`polygon()` with a rounding radius** (css-shapes-2 `round`): Chromium rounds the vertices; Firefox does not and draws the sharp
  polygon (ruling `clip-path-polygon-round`).
* **`border-shape`** (css-borders-4): Chromium draws it; Firefox 158 does not and draws the plain box. With one shape the border is
  a stroke of the border width centered on the shape (default `half-border-box`); with two it is the area between them; the
  box's radii are ignored (`border-shape-radius-ignored`) and the background is clipped to the outer shape.

## 22. Ruby annotation metrics

Probed 2026-12-15 in the pinned Chromium and Firefox: a red base `HHHH` (or `AAAA`) with a blue `rt` over or under it, the distance
between the two baselines measured from the glyphs' bottom rows, in Lato, Liberation Mono, Sans and Serif, DejaVu Sans and
three WPT test faces (`CanvasTest`, `-ascent256`, `-descent0`), at base/annotation sizes 120/30, 120/60, 120/120 and 60/120, with the
base's line height 1, normal and four times its size, and with the `rt` line height unset and `normal`. Neither changes a
distance, in either browser: the line height of neither box is read.

* **The distance is `a * base size + b * annotation size`** (over; under swaps the two), and `a + b` is 1 on a face whose ascent and
  descent do not exceed the em. Firefox's `(a, b)` are the faces' ascent and descent half-leaded to the em, i.e. the metrics
  under `line-height: 1`, `((1 + A - D) / 2, (1 - A + D) / 2)`, on all eleven faces and both positions (Lato .90/.10 against
  .887/.113; Liberation Mono .767/.233 against .766/.234; the test face of ascent 256 and descent 256 over a 1024 em, .50/.50, where
  a face's content area would give .25/.25; the face with a descent of 0, .867/.133 against .875/.125), taking the typographic
  ascent and descent where `fsSelection` bit 7 is set and the hhea ones where it is not (the canvas of each browser reports the same).
* **Chromium agrees where the ascent and descent add up to the em** (the plain test face: .75/.25), and keeps the content area where
  they add up to less (ascent 256 and descent 256: .25/.25, so 60 where Firefox has 120 at 120/120; descent 0: .75/0). Where they
  add up to more than the em (Lato 1.2, Liberation Sans 1.12) it stands between the two, to about a pixel and a half either side
  of the em-scaled reading `A / (A + D)`, which the typographic and the hhea readings (Lato .805/.195 and .987/.213) each miss by
  more at the other faces. No formula of the face's metrics fitted every face, so it is a split and not a rule.
* **Probed again 2026-12-21** in Chromium 159 and Firefox 162 (Lato, Liberation Mono and Sans, the three test faces, all four pairs
  of sizes, with the sample sheet's `line-height: 1` and with `normal`, which again changes nothing). Firefox no longer raises a face whose ascent and
  descent add up to less than the em: for `-ascent256` and `-descent0` it keeps the content area, over and under, and has every
  distance Chromium has. Where they add up to more it still has the em box, its ascent and descent half-leaded; Chromium's two
  distances add up to the em there too, to a pixel, divided otherwise (Lato at 120/30: 103 over and 49 under, Firefox 110 and 40).
* **Followed: the content area, held to the em box.** css-ruby-1 §box-style says `line-height` "does not apply" to a ruby annotation, so the
  sample sheet's `line-height: 1` gives it no leading, and §interlinear-layout stacks the containers "without any intervening
  space"; how high the content area is, css-inline-3 leaves to the user agent (`inline-sizing: normal`, "this specification does not
  specify how"), and both browsers hold it to the em; how what is over is divided is Firefox's. `layout-inline`'s `ruby_em_leading`, which
  `layout` sets, is this. The case `ruby-annotation-metrics` holds the first half (`-ascent256`), judged by both browsers. The case
  `ruby-annotation-lato` sets Lato at 40 px over a 100 px line, where the annotation over it stands where both browsers put it
  and Firefox alone puts the base a pixel lower. `-descent0` (a pixel off, at a half-pixel distance) is not in a case.
* **What is painted over what**, probed 2026-12-21 with `-ascent256`, whose glyphs reach past its ascent into the annotation over
  them, and with emphasis marks, line-throughs, shadows, negative margins and positioned boxes. Both browsers paint an annotation over
  its base, the base's line-through and its shadow; a positioned or translucent one over the line's text; one with a negative `z-index` under
  it; and a positioned base over its annotation (`ruby-paint-order`). They split on text after the ruby in the line: Firefox paints
  it over the annotation, as the tree order of css-position-4 §painting-order has it and CSS Ruby 1 does not say otherwise, and Chromium paints a
  line's annotations after all of its text. The text is followed (`ruby-paint-order-later-text`).
* **What is inside an annotation**, probed 2026-12-24 with Ahem. Both browsers draw each inline box's text in its own color, with its own
  lines, shadow and marks, moved by its own `position: relative`, and under the annotation's background for a negative `z-index`; neither
  carries a line of the ruby, or of what it is in, to the annotation; both take a line of the annotation over the whole column under
  `space-around`, and through the base of a ruby nested in it (`ruby-annotation-content`). They split where `ruby-align` is `start`, `center`, or
  `space-between` with no place to spread: Chromium still underlines the whole column and Firefox the text. css-text-decor-4 §line-decoration draws a
  line "across all text", and what those alignments leave is no text's, so the text is followed, as in Firefox.
* **Emphasis marks** are painted by both over their own text and its underlines and under its line-throughs and the text after them, as
  css-text-decor-4 §painting-order says (`text-emphasis-paint-order`). A mark's shadow is under the text in Firefox, as that list has
  it, and over it in Chromium (`text-emphasis-over-text`); on selected text Chromium draws the mark in the selection's color and
  Firefox in its own (`highlight-emphasis`); where the highlight sets no color, both draw it alike (`highlight-emphasis-drawn`).

## 23. 3D rendering contexts, drawn

The cases `transform-perspective-*` and `transform-3d-*` (every case of them that has a plane in perspective or in a context) were
recorded in both browsers and are drawn through the scene's projective item.

* **Geometry agrees.** In every case the two browsers draw the same polygons (the edges of a plane in perspective, the order of the
  planes by depth, and which planes are hidden), and differ only in the anti-aliasing of a slanted edge by up to a third of the
  range (a rotated plane, an Ahem line in perspective). Cases whose browsers agree to the bit under a flat chain stay `EXACT`;
  the others are held to the ink (`TEXTINK`) by the rulings `transform-perspective-*` and `transform-3d-intersect-*`.
* **Intersection.** `transform-3d-intersect-*` (two planes crossing, in either document order; a flat plane crossed by one turned
  about x; three planes) are drawn by Chromium cut along the line where the planes meet, which is what CSS Transforms 2 gives; Firefox
  lets document order decide (section 9). Our picture is held to Chromium's, whose result the text's own steps and the case's
  geometry confirm.
* **Cuts.** Along the line where a plane is cut to be ordered, Firefox lets a quarter of what is behind it through, and Chromium
  nothing (`transform-3d-cut-seams`: white planes over a black bar). Chromium is followed.
* **Depth order.** Planes of a context are drawn by depth, not in document order (`transform-3d-depth-order`, `-orthographic-order`,
  a cube with its backs visible or hidden); under a perspective alone (`transform-style: flat`) the children stay in paint order
  whatever their depth (`transform-perspective-flat-order`). Both browsers agree.
* **`backface-visibility`.** It is read from the plane's own box (`transform-3d-backface-flat-parent`: a visible child of a hidden
  parent is drawn turned away, a hidden child of a visible parent is not) and from the sign of the plane's normal through the
  inverse of its matrix, so a plane turned by perspective alone or by more than 90 degrees is hidden
  (`transform-3d-backface-perspective`). A cube of six hidden-back planes and the same cube with the backs visible show the same
  three faces.
* **Flattening.** An ancestor with `overflow` other than `visible` forces its subtree flat in both
  (`transform-3d-flat-ancestor-overflow`: the child's depth does not order it against the planes of the context).
* **A perspective on a child of the perspective's element only.** `perspective: 150px` on a plane inside a context that is under a
  `perspective` of its own varies `w` twice (`transform-perspective-nested`), the inner in the plane of its element. A transform list
  with `perspective()` varies `w` in the box's own chain (`transform-perspective-function`).
* **`-webkit-` forms.** `-webkit-perspective`, `-webkit-perspective-origin`, `-webkit-transform-style` and `-webkit-backface-visibility`
  are the same properties in both (`transform-perspective-webkit`).
* **Not drawn, and refused by name (5.11b.1).** A context root with no transform of its own that is the child of a perspective
  element: layout gives such a box no node, so the perspective is not applied to its planes (`refuse-perspective-untransformed-root`). A
  context root with no transform under a plane that does not flatten (`refuse-preserve-3d-under-perspective`).
* **Seams.** The scene fills a projective piece as one convex polygon. Two pieces that share an edge (a plane cut by another) are
  composited one over the other, which leaves a faint seam where the shared edge has partial coverage, so the ordering does not cut
  planes that share no area of the screen (a cut that would change nothing).
* **What the cases can see.** The class `TEXTINK` sees where ink is and how much, not its color, so each case in which the order or
  the cut matters has a plane of the page's own color (white): an order that is wrong covers ink with it, or shows ink it should
  hide, and the silhouette changes.

## 24. Color scheme, forced colors and highlights

Measured in the pinned Chromium and Firefox with `record.py` (the cases `highlight-*`, `forced-colors-*`, `scheme-*`, `print-color-adjust-*`).

* **Forced colors.** Chromium (`Emulation.setEmulatedMedia`, `forced-colors: active`) and Firefox (`browser.display.document_color_use`
  = 2, a preference of the session, so a recording is a session of its own) draw the same page to the bit: background `Canvas`, text and
  borders `CanvasText`, shadows and gradients gone, and `forced-color-adjust: none` keeps the author's colors. With the dark theme
  (`prefers-color-scheme: dark` with it) Chromium draws white on black; Firefox has no such mode, so those cases are Chromium's only.
* **A selection in forced colors mode.** Both browsers ignore the author's `::selection` colors and use their own system `Highlight`
  (`#37336d` in Chromium, `#3399ff` in Firefox) with a white text color, and Firefox does so also without a `::selection` rule. CSS
  Pseudo-Elements 4 gives the selection the paired default colors `HighlightText` and `Highlight` (and the target text `MarkText` and
  `Mark`), which is what an empty author style sheet gives and so what Color Adjust 1 forces them to; the painter draws those of the
  environment's palette (`forced-colors-selection` and `forced-colors-target-text`, analytic). Chromium draws the pair even under
  `::selection { forced-color-adjust: none }`, which the draft's opt-out forbids; the painter keeps the author's colors there.
* **A registered highlight in forced colors mode.** Chromium draws it in its `Highlight` pair; Firefox draws the text in `CanvasText`
  with no visible background. It has no paired default colors, so the painter follows the text's forcing, which is Firefox's picture
  (`forced-colors-highlight`).
* **Palettes.** `Canvas` in a dark scheme is `#121212` in Chromium and `#1c1b22` in Firefox, and `LinkText` is `#00009f` against
  `#0000ee`; the painter takes markup's default palette, and the cases that would show them are analytic with a reference of that palette.
* **A dark scrollbar.** Under `color-scheme: dark` Chromium's track is `#2c2c2c` and its thumb and arrow buttons `#9f9f9f` (arrows beside
  the track, which the painter draws only with its buttons option); Firefox's scrollbar is the same under both schemes in the pinned
  build, so `scrollbar-chromium-dark` is Chromium's.
* **Selection and registered highlights.** Both browsers draw the background under the text and the highlight's color over the glyphs,
  and agree on priority and on the order of equal priorities (the later registered over the earlier). Only one selection range can be
  set, so a case with two ranges is a registered highlight. `::target-text`, `::search-text`, `::spelling-error` and `::grammar-error`
  cannot be made to appear in a screenshot, so those cases are analytic, with spans for the reference.
* **`currentColor` in a highlight.** Chromium takes the color of the layer below, as the draft says; Firefox keeps the element's own.
* **`font-palette: normal` and the scheme.** Neither browser chooses a dark or light palette for `normal` under `color-scheme: dark`,
  where the draft says a user agent should; the painter follows them (`scheme-font-palette-normal-dark`).
* **Cells.** At `line-height: 1` and an Ahem em box both browsers cover exactly the glyph cells; a highlight's cross extent in the
  painter is the line box (what the draft allows, and what Chromium does at a taller line).

## 25. Fill and stroke of text

Neither pinned browser applies `fill`, `stroke` or their longhands to HTML text (the SVG properties of the same names are
read on SVG content only), so the cases `fill-*` and `stroke-*` are analytic: each is held to a page of plain boxes drawn from
the specification's own geometry over an Ahem glyph, whose outline is the em square, traced clockwise from its top left corner.
Both browsers draw `-webkit-text-stroke` (`text-stroke-*`), centered on the outline over the fill, honoring `paint-order` and
a transform; both ignore `stroke-*` where it is given. Both leave the text stroke out of a `text-shadow` (the shadow is of the
fill's silhouette), while css-text-decor-4 says an outer shadow includes any text stroke: `text-stroke-shadow` follows the text.
`fill-opacity` and `stroke-opacity` differ by one level from the browsers' composited alpha (section 4's truncation).

A color glyph's layer in the text color (palette index 0xFFFF) takes the fill color and never the color of `-webkit-text-stroke`.
css-fonts-4 says the index "should be rendered according the 'color' property"; no browser does where the two differ. With
`color: green` and no stroke, Chromium 159, Firefox 162 and Firefox 163 beta 7 draw the layer blue under
`-webkit-text-fill-color: blue` and draw nothing under `transparent`. The Compatibility Standard says of the fill color only that
it "defines the foreground fill color of an element's text content", and names no color fonts.

With a red stroke the browsers part. Chromium draws the layer in the stroke's red, over an opaque fill too. Firefox 162 draws it
in the fill color, but black where that is transparent, its bug 2093718; 163, with the fix, draws nothing there. The bug has two
accounts of WebKit: its report saw red in a Playwright build, its fix says Safari Technology Preview takes the fill color.
`compat/webkit-text-stroke-colr-foreground-color-001` and `-004` are written for the fixed behavior: a transparent fill and a red
stroke, against `color: transparent` with the same stroke. Nothing is drawn here on either side, as in Firefox 163. `-001` also
has a mismatch page, 10000 red pixels, which is what is drawn here too, so it does not pass by drawing nothing at all; `-004` has none.

`color-glyph-fill-color` and `color-glyph-fill-color-stroke` hold the same rule where something is drawn: a blue fill color, green
`color`, without and with a magenta stroke. Both browsers draw the first blue; Chromium draws the second magenta, and Firefox,
which is followed, blue.

## Using this file

Each case's class is computed by the checker from the two recordings (`EXACT` if they agree, `ENVELOPE` if one
envelope contains both, a ruling in `rulings.tsv` otherwise). The rulings written now are the splits found above.

## 26. `url()` effects, sliced shadows and filters under a shear

Recorded in the pinned Chromium and Firefox.

- A filter, blur or shadow of a box whose map shears or scales the axes unevenly is applied in the box's own space by both browsers,
  and the result resampled by the map. The painter does the same; the antialiasing of the resampled edges is each rasterizer's.
- The shadows of a box broken over lines under `slice` are the unbroken box's, cut at each break (Chromium). The pinned Firefox
  paints the inset shadow beyond the break.
- A filter list with a `url()` that names no `filter` element: the pinned draft ignores the whole list; Chromium skips the one
  reference and applies the rest; Firefox draws nothing for the box. The painter follows the draft (`filter-url-missing`).
- `mask-border-source: url(#id)` naming a `mask` element masks nothing in either browser.

- The blur of a text shadow, measured by the second moments of its picture, is a circle on the device's axes in both browsers when the
  map is not a scale of the axes, and its size is not the same: Chromium scales the variance by the product of the lengths the map gives
  the two axes (2 under `skewX(60deg)`, 3 under `scale(3, 1)` too), Firefox does not scale it (1 there, and under
  `rotate(30deg) scale(2)`, where Chromium has 4). The painter keeps the box's own space (`text-shadow-blur-skew` is analytic).

## 27. `border-shape` with shadows, overflow and other border styles, and `text-shadow` spread

Recorded in the pinned Chromium; the pinned Firefox draws no `border-shape`.

- Every border style paints solid along a shape, in the color of the relevant side.
- An outer box shadow of one shape is cast by the stroke's outer edge and an inset one lies inside its inner edge; of two shapes,
  by the first and inside the second. A spread grows the outer shadow and shrinks the hole of the inset one.
- `overflow` clips to the stroke's inner edge, or to the second shape.
- Neither browser reads a `text-shadow` spread or `inset`; `text-shadow-spread` and `text-shadow-inset` are analytic.


## 28. foreignObject, inline SVG and SVG images

The cases `foreign-object-*`, `inline-svg-*`, `svg-image-*` and `iframe-basic`. Both browsers agree on every one except the
background of the `foreignObject` element itself: Chromium paints it over the rectangle, Firefox paints nothing
(`foreign-object-background`, followed to Chromium). Both browsers scale an SVG image that has a size and no `viewBox` to the
box it is drawn in, each axis on its own (`svg-image-img-no-viewbox-stretched`), and slice an SVG border image at its natural
size.

**`requiredExtensions`** (`foreign-object-required-extensions`): both browsers know the namespaces of XHTML and of MathML, alone or together,
with any white space about them, and no other: not that of SVG, not one of the two in another case. MathML Core asks for its own ("HTML and
SVG"); no text names XHTML's.

A `zoom` on the page magnifies the content of a `foreignObject` once, with the `svg`, and the document of an `iframe` with its
box, viewport units and media queries staying those of the box in the document's own pixels (`foreign-object-zoom*`,
`iframe-zoom*`); the browsers agree. A `zoom` on the `foreignObject` element itself is where they part
(`foreign-object-zoom-own`): Chromium draws as if there were none, as it does for every element inside an `svg`; Firefox
magnifies the content and not the rectangle. How `zoom` acts inside an `svg` is not settled (w3c/csswg-drafts issue 10490).

## 29. A selection over a replaced element

`highlight-replaced-selection` (an image with a padding and a border, `::selection { background: #f00 }`): Chromium lays the
color at four fifths over the border box, Firefox at one half over the content box. css-pseudo-4 asks for a semi-transparent wash
whose alpha the user agent may adjust, over at least the replaced object, so both conform; Firefox's is drawn (the picture shows
through). Our blend differs from Firefox's by one 8-bit level on some pixels.

## 30. A blurred backdrop under a turned box

`backdrop-filter-blur-turned` and `-skewed`. Chromium filters in the page's space, mirrors at the bounds of the turned box and cuts the result by the box; it
reads what is beside the outline (a clip that cut the source first would fade the ends, up to 186 levels). Firefox 158 leaves the
backdrop unfiltered. The filtered inside agrees; 35 edge pixels differ by up to 57 levels, so the case is held to TEXTINK.

`backdrop-filter-turned-in-border-shape` and `-two-border-shapes`: the masks of every clip above the box, and a turned box's outline, are composed into one.
Chromium does not cut the backdrop by the inner of two border shapes, so that case is held to its own reference. A skewed box, and a `url()` graph that needs
the box's own space, are read into that space and back (`-url-skewed`); two `feImage` graphs in one list are joined (`-two-image-urls`). Chromium draws
neither, so both have analytic references.

## 31. A fieldset

`fieldset-legend-decorations`: the two engines place the dashes of a dashed border differently, as for any box;
nothing else in the picture differs by more than antialiasing, and ours differs from Chromium's only in the
antialiased pixels of the curves (TEXTINK in both cases). `fieldset-scroll`: Firefox cuts the top of the
rendered legend of a rounded fieldset whose overflow is `clip`; Chromium draws it whole.

## 32. What Chromium 159 and Firefox 162 changed

The corpus was first recorded in Chromium 156.0.8078.47 and Firefox 158.0.1 and then again, with no case changed, in Chromium
159.0.8154.112 and Firefox 162.0.2. Of 1127 Chromium pictures 12 changed, and of 1037 Firefox ones 19. What each change is:

* **`text-decoration-inset`**: Chromium insets the line now, and the two browsers' pictures are the same, so the ruling is gone.
* **`text-overflow-marks`**: Chromium draws a string mark now.
* **Edges of `corner-shape` borders and clips** (nine cases, at most 58 levels on up to 343 pixels) moved in Chromium. A bevelled
  border shows it by itself; a bevelled or squircle background, a squircle border and plain rounded corners do not change.
* **`ruby-annotation-metrics`**: section 22.
* **A blur of 1 to 3 px** (`box-shadow-blur-small`, `text-shadow-blur-small`; one level in `box-shadow-radius-blur`) has other levels in
  Firefox, by at most 11; 4 px and more is unchanged.
* **`background-clip: border-area`** is drawn by Firefox now. A plain solid border is then Chromium's picture exactly
  (`bg-clip-border-area`, which both browsers now judge); dots, dashes, styled sides and shaped corners differ as those borders do.
* **`text-decoration-spelling-error`**: Firefox draws the two error lines wavy where it dotted them. Its headless mode had a look of its
  own that dotted them and gave scrollbars that take space; that is gone, and `PINS` asks for such scrollbars by a preference.
* **`text-decoration-spelling-error-dpr2`**: the two error lines are of CSS pixels in both browsers, so nothing of them is one device
  pixel. Chromium's, read at ratios of 1.25, 1.5, 1.75, 2 and 2.5, is one CSS pixel thick at each and swings 1.4 to a side in a wave
  of 6; at a ratio of 1 the same wave comes out lighter and lower.
* **One level** in nine `colrv1-*` cases, at most 9 in `colrv1-clip-box` and 21 on 32 pixels of `colrv1-transforms`, and at most 4 in
  `filter-url-transform`: Firefox's rasterizer. Not reduced further.
* `group-blend-color`, `colrv1-composite-blend` and `transform-3d-text` differ by one level between two hosts with the same browser.

## 33. The content edge, and flex and grid items

`flex-item-paint-order` and `grid-item-paint-order`: the browsers draw both cases alike, items whole and in order-modified document
order, `z-index` on an item that is not positioned included.

`flex-collapsed-items`: Chromium draws a flex item that says `visibility: collapse` as a hidden one, which keeps its room along the
line; Firefox takes the room away and leaves the line as tall as the item makes it, which is what css-flexbox-1 asks for. In a grid
(`grid-collapsed-items`) both hide it, as the text says.

`percentage-padding-content-edge`: both browsers put the content edge on the device pixel it rounds to as laid out, for a background's
color, for its image and for a replaced element, and take a zoomed padding or margin as zoomed once.

`image-svg-fractional-size`: an SVG image in a content box between device pixels is sized by the box as laid out and then fitted to the
pixels the object's edges round to; its `preserveAspectRatio` leaves no strip where the rounded sides have another ratio.

`filter-url-broken-inline`: both browsers take the filter region of an inline box broken over lines from all of its pieces; Firefox then filters
the first piece twice.

## 34. Framesets

`frameset-decorations`: Firefox draws the background CSS gives a frameset, and its outline and shadow; Chromium draws none of them. Neither
draws a CSS border on one or leaves room for one or for its padding. Both draw a `frame`'s background and borders. The background is
drawn, since css-backgrounds-3 applies it to every element, and the border is not.

`frameset-borders`, `-none`, `-dpr-2`: in the space between two tracks Chromium draws one rule in the frameset's color, as long as the frameset, the columns
first and the rows over them; from three device pixels on its first one is `#aaaaaa` and its last black. It draws the rule where a frame that has a
border is beside it anywhere along it, a nested frameset by its frames at that side, and none after the last row that has a frame. Firefox draws
bevels, cut at each frame, and takes a frame's own `bordercolor`. Without `bordercolor` Chromium's middle is `#d0d0d0` and the text's gray `#808080`,
which is drawn; the cases name a color. Where the first border is missing Chromium moves the tracks after it and Firefox does not.

## 35. Formulas

`math-fraction-*`, `math-radical`, `math-operator-*`: what a formula draws besides its text, in STIX Two Math and in bars alone.

* **Color.** mathml-core paints a fraction bar with "the color of the `<mfrac>` element", and so for radicals and stretched operators.
  Chromium takes `color`; Firefox takes `-webkit-text-fill-color` where that is set. `color` it is. Neither browser gives them a
  shadow, a stroke, a decoration or the highlight of a selection, and neither cuts a `background-clip: text` to them.
* **Bars between pixels.** No text says how a bar is drawn whose edges fall between device pixels, and the browsers differ. In Chromium
  the ends go to the nearest pixel, and the thickness is that of a line: the middle goes to the nearest edge of a pixel, or to the
  middle of the pixel after it where the thickness covers an odd number of pixels from there, and then each edge to the nearest; at
  least one pixel is drawn. 72 of 72 bars read from its pictures (six thicknesses, offsets of quarters of a pixel, ratios of 1, 1.5
  and 2) are so, and `math-fraction-bars` and `math-fraction-bars-dpr` are identical to its recordings.
  So a bar 2.35 device pixels thick, as the font's is at 23px on a device of 1.5, is two pixels or three by where it falls
  (`math-fraction-bars-font`), in Firefox too. A formula whose baseline is elsewhere by part of a pixel can have the other.
* **Hinting.** Both browsers draw a sign from its unhinted outlines, also where they hint the text beside it: with hinted ones the
  parentheses of `math-operator-color` differed from Chromium by up to 202 levels, with unhinted ones by up to 79.
* **Tokens.** Both browsers hint the text of a token as they do other text, and take its box from the hinted ink. Layout has no hinter and
  measures the outline, so it is the outline that is drawn: `math-token-outline`, whose reference has the same characters under
  `text-rendering: geometricPrecision`. Chromium draws that without hinting, to the pixel as it draws ordinary text with the platform's
  hinting off. Firefox draws it to the pixel as text without the property, hinted, so its picture is no reference for an outline and
  the reference is recorded in Chromium alone.
* **The other text of a formula.** Neither browser tells it from text outside a formula. Two sizes of STIX Two Math and three of Lato, in
  an `mtext`, in a `span` in an `mtext`, in an `annotation` of `display: inline` and in a `span` in such an `annotation-xml`, are each to the
  pixel the glyphs of the same text in a `div`, with the platform's hinting and with it off (between the two up to 460 pixels differ,
  by up to 255 levels). Here a token has to be unhinted, so one of two things both browsers have is lost: that the text beside a
  token in a formula looks like the token's, or that it looks like the text outside. The first is kept; web-platform-tests asks for
  it (`non-mathml-children-in-annotation`). A hinter in layout would give both.
* **The radical.** The text puts the ascent of the surd at the line-over edge of the overbar, so that their tops are one line. Firefox
  does that; Chromium has the overbar half its thickness lower and the surd about a thickness lower. `math-radical` is judged by
  `math-radical-ref`, which sets the same outlines as text and the bars as boxes, by the numbers of the font.
* **Columns.** MathML Core's user-agent sheet gives every element `writing-mode: horizontal-tb !important`, and both browsers have it, so
  no page has a formula in a column. `math-radical-turned` is drawn without that sheet (`user-agent-sheet`, a declaration of the
  harness) and is judged by the same picture under a rotation.
* **Enclosures** (`menclose-*`). MathML Core has no `menclose` and Chromium draws none. MathML 4 has it and leaves every measure to the
  renderer; Firefox draws most notations with measures of its own, read here at 58.8px of STIX Two Math, where a stroke is 4px: a
  box about contents of 60 by 40px is 84 by 72 outside, so its padding is 8px along the line and 12px across it where layout has 0.4em and 0.5ex
  (23.5 and 13.9), and the ellipse of `circle` is nearly as large as the box. The head of an arrow is filled, and the only one drawn is
  `updiagonalarrow`, a name the text does not have; `rightarrow`, `northwestarrow`, `updownarrow` and `radical` draw nothing. So its pictures
  cannot hold ours. Each case is held to a page of the same picture, whose strokes were worked by hand from the size of the contents, the font size
  and the font's numbers, and which both browsers draw with SVG shapes. The pages of bars alone (`menclose-sides`, `-thin`, `-dpr`) are held
  to it exactly. `menclose-radical` is held to the picture of `msqrt`.
  What was taken from Firefox: the sides of a box are on whole pixels, as those of a CSS border are, and an ellipse is between them.
  What was not: where two strokes of one element cross in a color that lets the page through, Firefox draws the crossing darker, each stroke
  being painted by itself. The element is one drawing in one color here. No text says either.
* **Elementary math** (`mstack-*`). Neither browser lays out `mstack` or `mlongdiv`, so there is no picture to compare with. Each case is held to a page
  worked by hand from the sizes of its cells, the font size and the font's numbers. `mstack-bars` has what is made of bars alone (the lines of a stack, two strikes, the
  rules of four long divisions, a stack in a formula that goes from right to left) and is held to it exactly. `mstack-signs` has the characters and the
  slanted strikes.
* **A formula on several lines** (`math-lines`). Neither browser breaks a formula as MathML 4 has it, so the reference is worked by hand from the
  widths of Ahem's letters: an operator that is on two lines is drawn on both, a row has one background around its lines and the space between them, from
  either side, and an invisible times is drawn at a break.
  `math-lines-columns` has the lines of three formulas divided among columns, held to a page made the same way. Firefox divides a formula between
  its lines too, but not at the breaks MathML 4 has, and Chromium moves it whole.
* **Not in the cases.** Under `direction: rtl` Firefox mirrors the surd by the font's `rtlm` feature and Chromium does not. Chromium
  stretches `|` by itself beside a tall box, Firefox does not.

## 36. Tables

`table-separated`: both browsers draw a table's background and border once, round its cells, and no border of a row, a row group, a column
or a column group in the separated model; a cell's background and border are as tall as its row, with its content where `vertical-align` puts it.

`table-collapsed-tracks`: a cell that begins in a collapsed row, or all of whose columns are collapsed, is not drawn at all in either browser,
not even one with `visibility: visible`; one that spans a collapsed track and others is drawn whole and is clipped nowhere. Chromium lays such a
cell out again in what is left of it and Firefox leaves its content as it was. In a table that is `rtl` or vertical Firefox draws the cells away
from the table once a track is collapsed.

**Parts.** `table-parts`, `-columns`, `-shadows`: both browsers position a part's background in its own box, show it cell by cell, put columns under
rows wherever they are in the tree, ignore the part's own radius and `background-clip`, and give a column nothing but its background: no
shadow or outline, and no effect of `opacity`, `position`, a transform, a filter or a mask. In a cell that spans out of the part the background repeats
beyond the part's box in Chromium (`table-parts-spans`), as the text has it, and Firefox leaves the rest bare. It moves with a relatively
positioned cell in Chromium (`table-parts-moved`) and stays in Firefox; with a transformed cell in neither. `table-empty-cells`: where the cell
is hidden, Chromium still draws the row's background and Firefox does not, as CSS 2 has it. `table-parts-first`: Firefox draws all cells before
the blocks in any; Chromium draws a block over the cells before its own only.

**Collapsed borders.** Each border is a straight piece from crossing to crossing in Chromium, at every ratio with its edges rounded to whole
device pixels (`table-collapsed-joins`, `-styles`, `-origins`, `-dpr-1-5`, `-dpr-2`; 139 kinds of crossing were compared at 1 and 1.5, and 80 random tables at 1).
The crossing goes to the border that would win the conflict. Two sides of one box, as wide and of one style, are both drawn through it. Firefox
joins such sides by a slant. Dashes begin anew at every line of the grid and at every crossing. Borders of a hidden row, column or cell are drawn in
Chromium and those of a hidden cell alone in Firefox; those of a hidden table in neither.
`table-collapsed-layers`, `-units`, `-over`: the borders are over the blocks in the cells in both, but for Firefox where the table is a stacking context.
A cell that is painted later has its background cut inside the borders in both, and a row in Chromium; in Firefox a row's covers them. Such a cell has
no outer shadow in Chromium.
Chromium also cuts the row's background so behind such a cell; Firefox and the painter do not, since that background is under the borders.
Where a break parts two rows (`table-collapsed-column-break`, `-dpr-1-5`, `-dpr-2`), Chromium draws half of the line at the end of the one column or page and half
at the start of the next: 5 px and 5 px of 10, and one device pixel each of a 1px border at a ratio of 2. In print it lays its device pixels out as CSS px, so
that half of a 1px border is a whole CSS px in its PDF, at any resolution the PDF is shown in. Firefox breaks no table in columns; in print it draws the whole line
at the end of the page and nothing at the start of the next. The text says only that the borders of a row that is itself broken are not repeated.
A crossing at such a break is given anew on each side of it (`table-collapsed-crossings-column-break`, `-dpr-2`): the border along the break leaves it out for a
column border that wins against it and is on that side, whatever is on the other; and a column border that loses reaches the break all the same, under or over
the half, where in a table that is not broken it stops short. It does not go past the break.

**Not in the cases.** At a ratio of 1.5 a border one device pixel wide is 42/64 px in layout's units, so an edge that lies on half a device pixel in
both browsers can fall just short of it here and round the other way. It is not a matter of tables: of 45 nests, stacks and flex containers of boxes with
solid borders of 1 to 3 px, whole pixels in every other length, 30 have an edge one device pixel off at 1.5, and none at 1 or 2. So half of such a border, 21/64
px, is less than half a device pixel, and none of a 1px collapsed border is drawn along a column break at 1.5, where Chromium has one device pixel on each side.
`table-collapsed-column-break-dpr-1-5` has no such table for that reason.

## 37. Initial letters

`initial-letter-lato`: drop caps in Lato, whose ascent (0.987em) is far over its capitals (0.718em). Firefox does not implement the property.
Chromium puts a sunk letter where the text does: its capitals' top at that of the first line's capitals, its foot on the last line's baseline, its
box as wide as its outline, with the padding round it. It rounds the outline's box out to whole pixels, so that the text beside a letter begins up to one pixel later (68px for 66.7px beside a raised
"H"), which keeps it from being the case's reference. The reference `initial-letter-lato-ref` therefore has each letter, its background and each
line of text absolutely positioned at the numbers that the face gives, and both browsers draw that alike. A raised letter's lines are pushed down
by whole line heights, as CSS Inline 3 §raise-initial has them stay a line height apart and as Chromium does, so the space that the first line has
over its capitals is above the letter too.

## 38. The marks of a line, at a fraction of a pixel

`marks-fraction` and `marks-fraction-vertical`: an ellipsis and a string of `text-overflow`, a block ellipsis, a hyphen and the copies of a
leader, after content that ends at a fraction of a pixel, in both directions. Each is the picture of the same characters written out in the text, in
both browsers, for as much as they draw of it (`marks-fraction-recorded`, `-recorded-vertical`): neither has `line-clamp`'s newer form or
`leader()`. So a mark begins at its fraction. A rule that put it on a whole device pixel had been read from `text-overflow-marks` when the
advances of the text before it were still rounded; without it the marks there end where they do in both browsers, a pixel further.
Vertical text in Chromium is on whole pixels along the line, marks and words alike, and `text-overflow` in it hides the first character
too. Firefox does not clamp in `sideways-lr`. The vertical cases are in Ahem: both browsers keep the light hinter for a glyph that is turned
a quarter, and the painter does not (§15).

## 39. Where a block ellipsis goes

`block-ellipsis-anywhere`, by `-webkit-line-clamp`, the one spelling both browsers have: in a word, among no-break spaces, under `nowrap` and
`keep-all`, among preserved spaces, before punctuation and after an inline block, both put the mark where CSS Overflow 4 does since December 2026.
They part from it in two ways, which `block-ellipsis-alone` has with its lines written out as the reference. Where nothing fits beside the mark, both keep
the first letter or inline block and let the mark run out of the box; the text has the mark stand alone. And they cut the line at its end as it is
seen, so in a right-to-left block "incomprehensible" loses its beginning ("…ehensible"); the text displaces what is last in the content, and has the mark at the
paragraph's embedding level ("…incompre").

`block-ellipsis-marks` holds two things the painter does with the mark: `text-overflow` hides what of it passes the edge, and it is filled with the text
of its line that is of its face, size and color, so there is no seam between the two at a fraction of a pixel. Its golden row is its reference's pixels.


## 40. Lengths at a ratio that is not whole

`outline-offset-dpr15`: at 1.5 an `outline-offset` of 3px is 4.5 device pixels, and Chromium snaps it to 4 as it does a border width, a
negative one the same away from zero, and one of 0.3px to 1; the working group resolved so (w3c/csswg-drafts issue 12906). Firefox does not yet:
its outline stands at the exact length, rounded with the box's edge. Chromium is followed.

`scroll-half-pixel-dpr15`: at 1.5 a scroll of 71px is 106.5 device pixels and one of 63px 94.5. Chromium moves the content by 107 and 95,
and in Firefox every edge in the scroll container is one pixel further to the right and the bottom, where the half rounds an edge to.
Both draw sharp edges. The text gives a position no precision; Chromium is followed.

`device-px-borders-dpr125`, `-dpr15`, `-dpr3`: 54 small pages in one, of boxes with borders of 1, 2 and 3px, nested, stacked with and without margins,
floated and in flex containers. The two browsers draw each of the three pictures alike to the pixel. A border is a whole number of device pixels wide, and what
stands around it is laid out from that width.

`image-pixelated-dpr15`, `image-pixelated-transform-dpr15`: a pixelated image at 1.5, at its own size, enlarged, reduced, cut by `object-fit`, as tiles, and
flipped, turned and scaled. The two browsers draw both pictures alike to the pixel: each device pixel is sampled at its center, and a center on the edge
between two source pixels takes the earlier.

**Where the tiles of a background fall** (`background-repeat-fraction`, `background-no-repeat-fraction`, both also at 1.5, `image-pixelated-tile-phase-dpr15`).
Measured with a picture of four columns that all differ, over four places of the box, five positions and six sizes, repeated and not, at 1 and at 1.5.
* **Repeated:** both browsers sample one pattern that goes on over the tiles, at the exact size of the tile; no tile is stretched to whole pixels. Chromium begins
  the pattern at the exact position in the rounded box; Firefox rounds the place where it begins to a pixel. Chromium is followed.
* **Not repeated:** Chromium rounds the start and the size, each by itself, and the image is a pixel wide at the least; Firefox rounds the two edges, so that the
  width changes with the place and an image of less than a pixel may not be seen. Chromium is followed.
* **What the size and the position are found in** (`background-place-in-laid-out-box`), measured on 864 boxes of four widths at six places, with six
  positions and five sizes. Not repeated: both browsers find them in the box as laid out, whose edges are at fractions of a pixel, and round what comes of it;
  the browsers agree on 549 of the 864, and the painter with both on all but 12 of those. Repeated: Chromium takes the free space from the box as laid out and begins at the rounded edge.
* **An SVG image** (`background-svg-small`, also at 1.5): not repeated, neither browser draws it where a side of its size rounds to nothing, though Chromium does
  widen a raster to a pixel there; from half a pixel on it is a pixel wide in both. One whose side comes from its ratio and is a fiftieth of a pixel is a line
  too faint to see in Chromium, and nothing in Firefox and here. Repeated, one that rounds to a pixel is drawn whole into each pixel by both.
  A larger one is one pattern at its exact size in both, as a raster is, and a pixel that holds parts of two copies has the sum of them; measured with four
  stripes at eight sizes and four places, at 1 and at 1.5 (`background-svg-fraction` holds that no line shows between the copies). Chromium makes the tile
  into pixels first and Firefox smooths it in another way, so the colors where two stripes meet differ in all three.
  Where it rounds to nothing Firefox still covers the area and Chromium draws nothing (`background-svg-small-repeat`, also at 1.5): the text repeats the
  image as often as it takes to cover the area, and Firefox is followed.
* **One exception in Chromium, not followed:** a repeated tile whose size rounds to the size of the box (20.69px, 20.94px and 21.31px in a box 21px high) is drawn
  as if it had the box's size. Firefox keeps the length, as the text has it, and so does the painter. No case holds this.
* The sizes and positions of the repeated cases are whole 64ths of a pixel, in which Chromium keeps a length, and leave no pixel's center on an edge between two
  source pixels: on such an edge Chromium takes now one and now the other from tile to tile.

**Moved by a part of a pixel** (`image-pixelated-translate-dpr15`, `background-repeat-translate-dpr15`): a translation of three quarters of a device pixel across
and three eighths down. Chromium covers the pixels at the edges in part (a quarter of a pixel is 190 of 255 over white) and draws the tiles of a background
without a seam between them; Firefox moves the picture to a whole pixel. Chromium is followed.

`background-gradient-tiles-translate-dpr15`, `background-svg-tiles-translate-dpr15`, `background-round-corners-translate-dpr15`: the same translation, of gradients and of
an SVG image, and one of half a pixel each way of areas with round corners. Firefox moves each to a whole pixel. In Chromium:
* No tile of a gradient or an SVG image shows a seam: two tiles that meet inside a pixel cover it once between them.
* In an area with round corners, one background picture that fills it (a raster, a gradient, an SVG image) covers a moved edge once, as a background color does.
  Tiles in such an area, of any kind, and an `<img>` cover it twice: a quarter of a pixel is a sixteenth there.
* An SVG image that is not repeated, one in an `<img>`, and a repeated one of which one tile covers a square area, cover their edges twice too, and leave out a
  pixel that they cover less than half. Where the box cuts the image, the cut is at a whole pixel. Measured at sixteen places, sixteenths of a pixel apart
  (`background-svg-lone-translate`). The second covering counts four rows a pixel there, so the cases are moved down by quarters.
* One SVG image all over an area with round corners covers its edge once, repeated or not (`background-svg-lone-translate-round`).
* One tile of a gradient over a whole box has the color of its own end at a moved edge (`background-gradient-lone-translate`), and so has an SVG image
  (`background-svg-lone-translate-edge`, whose corners are too small to see, since `TEXTINK`, the class of a curve, does not see colors).
* A background that scrolls with its box (`local`) is cut at whole pixels by the scrollport, so that it shows in no pixel that this covers less than half, and fills
  one that it covers more. Only the scrolled content's own edges, where they are at the scrollport's, cover a pixel in part, and an SVG image's twice. The color, when
  it scrolls, covers the box's edges in part, and has no pixel covered less than half (`background-local-translate`). Round corners clip a layer once more, and the
  color not (`background-local-translate-round`). `local` on a box that is no scroll container, and `fixed` under a transform, are as `scroll` in both browsers.
* Chromium draws a gradient's tile into pixels first and samples those, so that a hard stop inside a tile (`#c00 50%, #0a0 0`) blends the two colors in the pixel it
  falls in, and does the same to an SVG image with hard edges. The painter takes the color at the pixel's center, as for a gradient that is not repeated, which is
  what CSS Images 3 defines for a point of the image; the SVG image of the case is a smooth ramp (`images/ramp.svg`). Unmoved, a tile of a fractional width has the same
  difference there, and Firefox makes such tiles whole pixels, of 8 and 9 for one of 8.29. Neither has the colors at the centers of the pixels all through, so
  `gradient-tile-fractional` is held to a copy made of a box for each column of pixels, in the colors reckoned for their centers.
* A curved edge is sampled at four rows a pixel there, so the case with round corners is moved by half a pixel each way, whose quarters those rows hold exactly.

Chromium refuses the viewport of a case at a ratio of 3 unless its window is given a size (`--window-size`, from there on only).

## 41. Regions

Neither browser has named flows, so `regions-chain` and `regions-stack` have references worked by hand from CSS Regions 1: the first from the widths of
Ahem's letters, the second from section 3.2, by which each region is a stacking context and each part of an element with a blend mode is a group of its
own and blends with the region that shows it. Its colors are pure, so that the product has no rounding.
## 42. The background of a `::first-line`

`first-line-background`, `first-line-background-vertical`: the two browsers draw both pictures alike to the pixel. The background is that of an inline box round
the content of the line: as high as the content area of the `::first-line`'s font whatever its line height, as long as the content with the margins of what is in
it, over floats and boxes of a negative `z-index` and under everything on the line. A line that ends at a forced break with nothing on it has none.

**Where they differ:**
* `first-line-background-nested`: the first formatted line of an element may be in a block inside it. Chromium draws the `::first-line` there, as css-pseudo-4
  has it; Firefox does not.
* `first-line-background-image`: Chromium places the images in the part of the content on the first line. Firefox places them in a box that goes on over the later
  lines. The box of a `::first-line` ends with the line, so Chromium is followed.
* `first-line-background-spaces`: spaces that hang at the end of the line (`white-space: pre-wrap`) are outside the box in Chromium and in it in Firefox. The text
  does not say; Chromium is followed. Preserved spaces that do not hang are in it in both.
* `box-shadow` on a `::first-line`: Chromium draws it, Firefox does not. It is not among the properties that apply, and is not drawn. `opacity` is among them;
  Firefox applies it and Chromium does not.
* `first-line-opacity`: Firefox has the `opacity` make a stacking context of all that is on the line, as that of an inline box does: of an inline box that goes on
  in the next line the part on this one, whether it is positioned or below the lines by its `z-index`, and a float and an absolutely positioned box that
  stand in the line's text. The text has a `::first-line` behave as an inline-level box, whose tags its fictional sequence closes and opens again where a line ends.
* `first-line-opacity-nested`: neither browser applies it where the line is in a block inside the element, Firefox since it gives such a line nothing of the
  `::first-line`. The reference is a copy with inline boxes made by hand.

## 43. A box in columns

`box-fragments-*`: what CSS Fragmentation 3, 5.4 says of a box a column's end divides, each picture compared with a hand-made copy in which the undivided box is behind
a clip for each column (`slice`), or each fragment is a box of its own (`clone`).

* **Firefox** draws both as its own drawing of the copies, for borders of every style, round corners (also ones that would overlap in a short piece), backgrounds and
  border images, in every writing mode. It is right, but its curves are anti-aliased and its dashes laid out otherwise than Chromium's, which the painter follows.
* **Chromium** under `slice` places dashes and images, stretches gradients and cuts border images otherwise; under `clone` it draws an image in some of the fragments
  only, or in none of them.
* So each case is held to its copy (`box-fragments-*-ref`) as Chromium draws that; `box-fragments-border-image`, which has neither curves nor dashes, to Firefox.
* **Shadows** (`box-fragments-shadow`): neither. Chromium has a strip of an inset shadow at the top of each later fragment, and Firefox draws an outer shadow past the
  cut.
* **`overflow: clip` with round corners** (`box-fragments-overflow`): the two clip to different corners, both others than the copy's.
* **Tables** (`box-fragments-table`): Firefox moves these tables whole; Chromium divides them, and draws the table, the row group and the cell as the text has it but for
  the place of the image in the cell, a pixel off.
* **Outlines**: both close the outline round each fragment. The text does not say.
* **A box that has ended** (`box-fragments-ended`): in the columns that only what overflows it reaches both draw its outline, round a fragment without height, and
  nothing else of it.
* **Masks** (`box-fragments-mask`, `line-fragments-mask`): Firefox masks each fragment by its part of the undivided box's mask, or by one of its own under `clone`, as the
  text has it. Chromium masks no fragment. For a mask element Firefox takes the box round all fragments, and it has no border mask, so
  `box-fragments-mask-element` is held to its copy. A mask of an inline box applies to the blocks in it (`inline-block-within-mask`), in Firefox.
* **`clip-path`** (`box-fragments-clip-path`, `line-fragments-clip-path`): neither. In columns Chromium begins the shape of the whole box again in each fragment, and
  Firefox clips all fragments by that of the first, or by the box round all for a clip element. On lines Chromium clips all of them by the shape of the first, and
  Firefox each by one of its own, or by the box round all. Neither reads `box-decoration-break`. CSS Masking 1, 5.1, has it
  control whether the reference box is each fragment's or the undivided box's (csswg-drafts 6383), so each case is held to its copy. The web-platform-tests `clip-path-inline-001` to
  `-003` and `clip-path-reference-box-004` ask for the shape of the first line on all, and fail here for that. Where the border boxes of two lines overlap
  (`line-fragments-clip-path-overlap`), each line is cut by its own shape and drawn over the one before it.
* **`clip`** (`box-fragments-clip`): neither under `slice`. Chromium has the rectangle in each fragment by itself, and Firefox moves it up from the second fragment on by
  less than what came before. Under `clone` both have it in each. The case is held to its copy.
* **`mask-clip: no-clip`** (`box-fragments-mask-unclipped`): Firefox as with other masks, but for the shadow round a sliced box, which it leaves out. Held to its copy.
  On lines (`line-fragments-mask-unclipped`) the mask of each is for what is on it, though it reaches over the others.
  A part on a first line with an opacity (`first-line-opacity-mask`) is painted after the lines below it and is the first part of the mask still.
* **`filter: url()`** (`box-fragments-filter-url`): neither. For lengths that are fractions of the box Chromium takes one as high as all fragments together and puts it at each, and
  Firefox filters once, over the box round all of them. css-break-3 has effects "applied per fragment", with the origin of each its own, so each is measured by itself here.
* **After the end of the box** (`box-fragments-ended-effects`): css-break-3 has the origin there that of an empty box at the start of the fragmentainer, and the shapes are that box's here.
  Chromium has a clip path of the box's own height in each later fragment, and Firefox shows nothing there.
* **`backdrop-filter`** (`box-fragments-backdrop`): neither. Chromium filters another place, as high as the undivided box; Firefox filters nothing. In the copy the
  pieces are cut by `overflow`, since a clip path would be the root of the backdrop.
  With a clip path (`box-fragments-backdrop-clip-path`) neither is right in the same way. On lines (`line-fragments-backdrop-clip-path`) both cut all the pieces by
  the shape of the first, and Firefox filters nothing.
* **A header shown over again** (`table-header-repeated-clip-filter`): Chromium has a clip path, a filter and a backdrop filter about each copy, and it is the one that repeats a header
  in columns. It masks nothing there, as in any fragment, and leaves an absolutely positioned box out of the later copies, so `table-header-repeated-mask` is held to boxes made by hand.

**An inline box that a block breaks** (`inline-block-within-decorations`, `inline-block-within-round`) is one box in two parts, as one that a line's end breaks. Under
`slice` both browsers leave out its border, its padding, its corners and the side of its shadow where it is broken; under `clone` both parts have them all. A gradient
goes over the two parts laid end to end in Firefox, to the pixel as in the painter. Chromium adds the length of the block between them. Under `direction: rtl` Firefox
has the two parts in the wrong order, so `inline-block-within-rtl` is held to a copy made by hand.
One that is a list item (`inline-block-within-list-item`) is broken the same way in both.
Under `slice` a moved shadow is under the start of the second part too, in Chromium (`inline-block-within-shadow`): css-break-3 has the box drawn as if rendered with no
breaks and sliced afterwards, and what is there is the shadow of the undivided box, not one of the broken edge. Firefox leaves it out there, as far as the shadow is moved.
Such an inline box as a stacking context (`opacity`, `filter`, `mask`, `isolation`) is painted over the block in Chromium, as CSS 2, Appendix E, has it, and as it is
without one; Firefox then paints the block over the part before it.

## 44. The modifiers of a url()

`url-integrity` gives a background image and a font the hashes of `integrity()`. Chromium 159 loads the file when any hash of the strongest algorithm
named is the file's, also when the metadata names no known algorithm or is empty, and shows nothing when none is. Firefox 162 implements no request
modifier (Mozilla bug 2038424): the declaration is invalid there, so neither the images nor the font load, whether the hash is right or wrong. Chromium
takes a `url()` with the same modifier twice for invalid, which the CSS Working Group resolved (w3c/csswg-drafts issue 12151); the grammar of the text,
`url( <string> <url-modifier>* )`, does not say it yet.

## 45. The blend mode of a shape in an inline `svg`

`inline-svg-blend-in-context` has a `rect` of `mix-blend-mode: multiply` in an `svg` over a colored box. Chromium 159 blends it with the box, as
Compositing 1 has it ("Everything in CSS that creates a stacking context" is an isolated group, and an `svg` in a page creates none), and not
where a `g` around it is isolated, has an opacity, or says so by `will-change`. Firefox 162 blends within the `svg` alone.

## 46. The shapes of disc, circle and square

`marker-symbols` has disc and square markers, outside and inside and right to left. Chromium 159 and Firefox 162 both draw shapes, not the
font's glyphs, at different sizes and places. Chromium's, from the font's ascent A in whole px: side (2A/3 + 1) / 2, top 3 (A - 2A/3) / 2
below the ascent, the circle a 1px stroke on the square's edge.  The rasterizers differ in the antialiasing of the edges alone, by at most 41 levels (class TEXTINK). A circle is left out: Chromium's 1px ring on a 5px square covers 13.7 px² where the geometry and
shape-cpu cover 15.7, which is the rasterizers' difference.

## 47. An SVG image of a ratio alone in a tile of a fraction of a pixel

`background-svg-contain-fraction` has `contain` give an image with only a `viewBox` of 2:1 tiles of 33, 29 and 45 px by half that. Firefox 162 draws
the picture from edge to edge of the pixels the tile rounds to, as this painter does by laying it out in the tile as it is and stretching the
picture to those pixels. Chromium 159 draws it smeared across its edges, as a raster scaled up. The web-platform-tests
`background-intrinsic-004` and `-005` want no strip of what is behind to show.

## 48. Glyph positions

Ahem at 10px on white, one variable at a time, the offset in steps of 1/64 px (and 1/128 px of `letter-spacing`): the run's
left, a box before the glyph, the spacing between glyphs, and `transform: scale(2, 1)`. Both browsers agree in all four.

* A glyph's origin goes to the nearest quarter of a device pixel, a half going up: 0 to 7/64 px draw as 0, 8/64 to 23/64
  as 0.25, 24/64 to 32/64 as 0.5. Each glyph of a run is placed so, not the run's first only.
* The quarter is of the device: under the scale the same thresholds fall at half the CSS offsets.

Vertical text, the same steps in `left` and in `top` (`writing-mode: vertical-rl`, sideways and `text-orientation: upright`):

* An upright glyph goes across to the nearest quarter of a pixel and down to a whole one, in both browsers.
* A sideways glyph goes across (its baseline) to a whole pixel in both. Down its line Chromium puts it on a whole pixel and
  Firefox on a quarter; no specification says, and the painter does as Chromium.
* Under `scaleY(-1)` Chromium keeps the quarters across and Firefox draws on whole pixels; the painter does as Chromium.

A print is not quantized: each browser hands its PDF writer the positions it laid out, and the pixel programs set
`exact_glyph_positions` for one (`tools/mixed`'s print pages differ where they do not).

Not probed, and left as laid out: rotated and skewed text, and `scaleX(-1)`.
