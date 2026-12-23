# Ghoti.io Layout Paint

Turn a laid-out web page into a list of things to draw: backgrounds, borders, text,
images, shadows and the rest, in the right order and with the right clipping. A
renderer then draws the list into an image.

It opens no window and does not draw pixels itself, so you can pair it with the
renderer you like.

It is written in C17, works from C++, and is part of the
[Ghoti.io suite](https://github.com/Ghoti-io/suite).

**Contents:** [Which layout library do I want?](#which-layout-library-do-i-want) · [A first look](#a-first-look) · [Get it](#get-it) · [What's in the box](#whats-in-the-box) · [Good to know](#good-to-know) · [Learn more](#learn-more) · [Platforms](#platforms-and-status) · [Working on Layout Paint](#working-on-layout-paint)

## Which layout library do I want?

Three libraries turn text and pages into something you can draw. Each builds on
the one before it, so take only as many as you need:

1. [**Layout Inline**](https://github.com/Ghoti-io/layout-inline) sets paragraphs:
   text in, positioned glyphs out. It needs no HTML or CSS.
2. [**Layout**](https://github.com/Ghoti-io/layout) arranges whole pages: a styled
   HTML document in, positioned boxes out. It uses Layout Inline for the text.
3. **Layout Paint** (this one) turns a page from Layout into a list of things to draw.

Before them, [Markup](https://github.com/Ghoti-io/markup) reads the HTML and CSS. After
them, a renderer such as [Shape CPU](https://github.com/Ghoti-io/shape-cpu) draws the list.

## A first look

This starts from the program in [Layout's README](https://github.com/Ghoti-io/layout#a-first-look),
which lays out a page with a sidebar. Save this function as `draw.c`:

```c
#include <ghoti.io/layout-paint/layout-paint.h>
#include <ghoti.io/shape-cpu/shape-cpu.h>
#include <stdio.h>

// Draw a page into an image and show it, one character for every 20 by 50 pixels.
int draw(const GLAY_ContextOptions * options, GLAY_Context * layout,
    const GLAY_LayoutResult * result, const GLAY_Environment * window) {
  GLAYPAINT_Painter * painter = NULL;
  GLAYPAINT_Report * left_out = NULL;
  GLAYPAINT_Error err = {0};
  GSHSCENE_Store * store = NULL;
  GSHSCENE_List * list = NULL;
  GSHSCENE_Report * report = NULL;
  GSHSCENE_Sink * renderer = NULL;
  GIMG_Raster * image = NULL;
  int status = 1;

  // 1. Turn the laid-out page into a list of things to draw.
  GLAYPAINT_Options paint = glaypaint_options_default();
  paint.registry = options->registry;
  paint.tree = options->tree;
  if (glaypaint_painter_create(&paint, &painter, &err) != GLAYPAINT_OK
      || gshscene_store_create(NULL, NULL, &store) != GSHSCENE_OK
      || glaypaint_paint(painter, layout, result, window, store, &list,
             &left_out, &err) != GLAYPAINT_OK) {
    fprintf(stderr, "could not paint: %s\n", err.message);
    goto done;
  }
  for (size_t i = 0; i < glaypaint_report_refusal_count(left_out); i++) {
    printf("not drawn: %s\n", glaypaint_report_refusal(left_out, i)->property);
  }

  // 2. Draw the list into an image.
  GIMG_Pixel_Format format = GIMG_PIXEL_RGBA8;
  if (gimg_raster_create(800, 600, &format, GIMG_RASTER_OWNED, NULL, 0, &image)
          != GIMG_OK
      || gshcpu_sink_create(NULL, NULL, NULL, &renderer) != GSHCPU_OK
      || gshscene_report_create(NULL, NULL, &report) != GSHSCENE_OK) {
    goto done;
  }
  GSHSCENE_Target target = {0};
  target.kind = GSHSCENE_TARGET_RASTER;
  target.surface = image;
  GSHSCENE_Render_Request request = {0};
  request.list = list;
  request.target = &target;
  request.report = report;
  if (gshscene_sink_render(renderer, &request) != GSHSCENE_OK) {
    goto done;
  }

  // 3. Show it: '#' for dark, '-' for light, '.' where nothing was drawn.
  const unsigned char * pixels = gimg_raster_pixels_const(image);
  for (size_t y = 25; y < 600; y += 50) {
    for (size_t x = 10; x < 800; x += 20) {
      const unsigned char * p =
          pixels + y * gimg_raster_stride_bytes(image) + x * 4;
      putchar(p[3] < 128 ? '.' : p[0] < 128 ? '#' : '-');
    }
    putchar('\n');
  }
  status = 0;

done:
  gimg_raster_destroy(image);
  gshscene_sink_destroy(renderer);
  gshscene_report_destroy(report);
  gshscene_list_destroy(list);
  glaypaint_report_destroy(left_out);
  gshscene_store_destroy(store);
  glaypaint_painter_destroy(painter);
  return status;
}
```

Then change three things in Layout's `boxes.c`:

1. Give the page some color. Use `"nav { height: 300px; background: navy }"` and add
   `"main { background: silver }"` below it.
2. Declare the function above `main()`:

   ```c
   int draw(const GLAY_ContextOptions * options, GLAY_Context * layout,
       const GLAY_LayoutResult * result, const GLAY_Environment * window);
   ```

3. Replace the call to `print_boxes()` and the `status = 0;` after it with
   `status = draw(&options, layout, result, &window);`, and delete `print_boxes()`.

It prints the page, sidebar on the left:

```
##########.-----------------------------
##########.-----------------------------
##########.-----------------------------
##########.-----------------------------
##########.-----------------------------
##########.-----------------------------
........................................
........................................
........................................
........................................
........................................
........................................
```

## Get it

Layout Paint comes with the Ghoti.io suite. Follow the
[suite's instructions](https://github.com/Ghoti-io/suite) to build and install
the libraries, then compile your program with:

```bash
cc -o page boxes.c draw.c $(pkg-config --cflags --libs ghoti.io-layout-paint-0 ghoti.io-shape-cpu-0)
```

The suite's "Use a library in your program" section covers the setup this
command needs.

## What's in the box

`#include <ghoti.io/layout-paint/layout-paint.h>` brings in everything.

| I want to... | Header | Start with |
| --- | --- | --- |
| Paint a page | [`painter.h`](include/ghoti.io/layout-paint/painter.h) | `glaypaint_painter_create()`, `glaypaint_paint()` |
| Supply images and SVG drawings | [`painter.h`](include/ghoti.io/layout-paint/painter.h) | `GLAYPAINT_Content` |
| Show selected or highlighted text | [`painter.h`](include/ghoti.io/layout-paint/painter.h) | `GLAYPAINT_Highlights` |
| Draw buttons and other form controls | [`painter.h`](include/ghoti.io/layout-paint/painter.h) | `GLAYPAINT_Widgets` |
| Use the system's colors | [`painter.h`](include/ghoti.io/layout-paint/painter.h) | `GLAYPAINT_Platform` |
| Find out what was left out | [`report.h`](include/ghoti.io/layout-paint/report.h) | `glaypaint_report_refusal_count()` |
| Cap the work a page may cause | [`limits.h`](include/ghoti.io/layout-paint/limits.h) | `GLAYPAINT_Limits` |

## Good to know

- **Check the report.** What the painter cannot draw, it leaves out and names in the
  report. Set `strict` to make it fail instead.
- **Images are yours to load.** The painter never opens a file or a URL. Give it a
  `GLAYPAINT_Content` with functions that return decoded pictures. Without one, an
  image is an empty box.
- **Form controls are yours to draw.** Without `GLAYPAINT_Widgets`, a button or a
  checkbox is painted from its CSS alone.
- **Text needs no extra setup.** It uses the fonts you gave to Layout.
- **Paint the latest layout.** Pass the context, its newest result and the same
  `GLAY_Environment` you laid it out with. Scroll positions and the screen's pixel
  ratio come from there.
- **Keep the painter and the store.** One painter draws many frames, and the store
  reuses what did not change since the last one.
- **For a high-resolution screen,** set `device_pixel_ratio` in the environment. The list
  is in device pixels, so make the image larger to match.

## Learn more

[Design](documentation/design.md) explains how each part of a page is painted, and
[where browsers disagree](documentation/design.md#6-where-the-browsers-split). For
the full reference, run `make docs` and open `docs/html/index.html`.

## Platforms and status

Layout Paint has not had its first release, so its API can still change.

| Area | State |
| --- | --- |
| Backgrounds, gradients, borders, rounded corners and outlines | Drawn |
| Text, underlines, color fonts, list markers and highlights | Drawn |
| Images, SVG and embedded pages | Drawn, from what you supply |
| Shadows, filters, masks, clipping, opacity and blending | Drawn |
| Transforms, in 2D and 3D | Drawn |
| Scrolled content and scrollbars | Drawn |
| Tables, floats, flexbox, grid and math | Drawn |
| Multi-column layout and printed pages | Not yet, because Layout does not lay them out |

| Platform | State |
| --- | --- |
| Linux | The main platform, tested with every change |
| Windows | Builds with MinGW, but no confirmed test results |
| macOS | Has build support, but no confirmed test results |

## Working on Layout Paint

Layout Paint needs these libraries, which the suite installs for you:

- [Layout](https://github.com/Ghoti-io/layout) and [Layout Inline](https://github.com/Ghoti-io/layout-inline) for the positions, and [Markup](https://github.com/Ghoti-io/markup) for the styles
- [Shape Scene](https://github.com/Ghoti-io/shape-scene) and [Shape Geometry](https://github.com/Ghoti-io/shape-geometry) for the list it writes
- [Font](https://github.com/Ghoti-io/font), [Image](https://github.com/Ghoti-io/image), [Vector](https://github.com/Ghoti-io/vector) and [Color](https://github.com/Ghoti-io/color) for text, pictures, SVG and colors
- [CUtil](https://github.com/Ghoti-io/cutil) and [Math](https://github.com/Ghoti-io/math) for the basics

The tests also use [Shape CPU](https://github.com/Ghoti-io/shape-cpu) and
[GoogleTest](https://github.com/google/googletest), and fonts that are downloaded once.
The fuzzer needs Clang.

From the directory that holds `suite/` and `libs/`, after a local install:

```bash
export PKG_CONFIG_PATH="$PWD/.local/share/pkgconfig"
libs/layout-paint/tools/fonts/fetch.sh
make -C libs/layout-paint test PREFIX="$PWD/.local"
```

| Command | What it does |
| --- | --- |
| `make test` | Runs the tests |
| `make test-asan` | Runs them with memory and undefined-behavior checks |
| `make pixel-score` | Draws the test pages and compares them with recorded browser pictures |
| `make fuzz` | Builds and runs the fuzzer |
| `make help` | Lists everything else |

## License

LGPL-3.0-only. See [COPYING.LESSER](COPYING.LESSER) for the license, and
[COPYING](COPYING) for the GPL text it is written as additional permissions
on top of.

Contributions are not being accepted at this time; see
[CONTRIBUTING.md](CONTRIBUTING.md) for what is useful instead.
