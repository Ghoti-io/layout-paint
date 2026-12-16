# Ghoti.io Layout Paint

The painting half of box layout: it is to lower a tree of positioned fragments,
as [layout](https://github.com/Ghoti-io/layout) produces them, to a
[shape-scene](https://github.com/Ghoti-io/shape-scene) list, which a shape
renderer can then draw. It is a library of its own so that a program that only
measures a layout links no painter. It is part of the
[Ghoti.io suite](https://github.com/Ghoti-io/suite).

**This library is at its first form.** It has the painter object, its limits and its report, and the gates and the
pixel harness that the lowering will be held to. Nothing is painted yet: `glaypaint_paint()` returns an empty list and
reports the page as refused, by name. Do not depend on it for anything else yet. See `documentation/design.md`.

## What it is to hold

- Walking a layout's paint list and emitting a `shape-scene` list for it: backgrounds, borders, outlines, text and
  decorations, images, gradients, clipping, scrolling and scrollbars, highlights, color management, groups, shadows,
  filters, masks, clip paths, transforms and 3D rendering contexts, the fill and stroke of text and `foreignObject`.

## What is implemented

- `glaypaint_version_string()` and `glaypaint_version_number()`.
- `GLAYPAINT_Result` and `glaypaint_result_string()`.
- `GLAYPAINT_Allocator` (cutil's `GCU_Allocator`) and `glaypaint_allocator_default()`.
- `GLAYPAINT_Limits`, with a default and a hard maximum for each field.
- `GLAYPAINT_Painter`, `GLAYPAINT_Options` and `glaypaint_paint()`, which validates its arguments, makes a closed list in
  the caller's scene store and reports every page as refused (`paint-list`) until the lowering is built.
- `GLAYPAINT_Report`: refusals by name and owner, and diagnostics.

There is no parser and no fuzzer, because nothing here reads input yet.

## Example

```c
#include <ghoti.io/layout-paint/layout-paint.h>
#include <stdio.h>

int main(void) {
  printf("%s\n", glaypaint_version_string());
  return 0;
}
```

Once the library is installed, pkg-config carries the include path, the
library and its dependencies:

```bash
cc -o show show.c $(pkg-config --cflags --libs ghoti.io-layout-paint-0)
```

The module name ends in the major version.

## Building

The library is C17; its tests are C++20 and use GoogleTest.
[cutil](https://github.com/Ghoti-io/cutil),
[layout](https://github.com/Ghoti-io/layout) and
[shape-scene](https://github.com/Ghoti-io/shape-scene), with what they depend
on, must already be installed where pkg-config can see them. A dependency it
cannot find is a hard error naming the fix.

```bash
make
make test
sudo make install
```

Pass `PREFIX=` to every `make` command to build against, and install into, a
prefix of your own. If a dependency is installed under a different prefix, add
its `share/pkgconfig` to `PKG_CONFIG_PATH`, and pass
`EXTRA_LDFLAGS=-Wl,-rpath,<that prefix>/lib/ghoti.io` so that the built
programs find it at run time.

| Target | What it does |
| --- | --- |
| `make test` | The unit tests, the symbol and build checks, the pixel gate against the recorded browsers, and the example |
| `make test-asan` | The unit tests under AddressSanitizer and UBSan |
| `make test-valgrind` | The unit tests under Valgrind |
| `make coverage` | Line coverage, per file |
| `make examples` | `examples/version.c` |
| `make docs` | The Doxygen manual, into `./docs` |

`make help` lists the rest.

## Dependencies

Found through pkg-config and named in the installed `.pc` file.

- [ghoti.io-color](https://github.com/Ghoti-io/color): gamuts and the spaces of tagged images.
- [ghoti.io-cutil](https://github.com/Ghoti-io/cutil): the allocator.
- [ghoti.io-image](https://github.com/Ghoti-io/image): decoded pictures and their color conversion.
- [ghoti.io-layout](https://github.com/Ghoti-io/layout): the fragments to be
  painted.
- [ghoti.io-markup](https://github.com/Ghoti-io/markup): the computed values
  the painter reads.
- [ghoti.io-shape-geometry](https://github.com/Ghoti-io/shape-geometry): the
  paths it builds.
- [ghoti.io-shape-scene](https://github.com/Ghoti-io/shape-scene): the list it
  writes.

## Status

Version 0.0.0. The painter draws the canvas, backgrounds, borders, radii, outlines, clips and
`visibility`, and refuses by name what it does not draw yet. Linux is the platform it has been built on; the macOS
and Windows branches of the Makefile have not been run.

## License

LGPL-3.0-only. See [COPYING.LESSER](COPYING.LESSER) for the license, and
[COPYING](COPYING) for the GPL text it is written as additional permissions
on top of.

Contributions are not being accepted at this time; see
[CONTRIBUTING.md](CONTRIBUTING.md) for what is useful instead.
