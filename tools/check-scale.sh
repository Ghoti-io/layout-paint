#!/bin/sh
#
# Fail if a source file finds out for itself how large a style's lengths are used, or
# how many layout units a pixel has.
#
# Both are questions with one answer each. What a computed length is multiplied by is
# glaypaint__used_zoom() (src/scale.h), so nothing else calls
# gmark_css_computed_effective_zoom() or gmark_css_computed_device_pixel_ratio(). Units per pixel is GLAY_UNIT_PER_PX, reached
# through the functions of <ghoti.io/layout/unit.h>, so nothing multiplies or divides
# by a 64 it wrote itself, or by the 128 of half a unit. A place that passes either by keeps the old scale when the
# answer changes, and at a scale of 1 nothing shows it.
#
# A 64 that is something else is listed in ALLOWED, by file and by the text of its line.
# An entry that no line needs any more fails, so that the list cannot outlive its reasons.
#
# The gate proves itself first, on every run, against fixtures it writes to a temporary
# directory, and refuses to scan the library unless the control passes, each plant is
# reported with its file and line, and the empty tree and a stale entry fail.
#
# Usage: check-scale.sh [--self-test-only]

set -u

PATTERNS='gmark_css_computed_(effective_zoom|device_pixel_ratio)[[:space:]]*\(
[*/][[:space:]]*(64|128)(\.0*)?[fFlL]?([^0-9.xXA-Za-z_]|$)
(^|[^0-9.xXA-Za-z_])(64|128)(\.0*)?[fFlL]?[[:space:]]*[*/]'

# file<TAB>text of the line
ALLOWED='highlight.c	128.0 / 255.0
highlight.c	64.0 * t->h.ratio
decor.c	(double)upm / 64.0
bordershape.c	FAR_OFF / 64
lower.c	k = floor(k * 64 + 0.5) / 64
lower.c	floor(fit * 64) / 64, 1.0 / 64'

# strip_comments <file>: the file with every comment blanked and string and character
# literals emptied (so neither a comment nor a "a/100" string is matched), one output
# line per input line.
strip_comments() {
  awk '
    BEGIN { inblock = 0 }
    {
      out = ""; i = 1; n = length($0)
      while (i <= n) {
        c = substr($0, i, 1); d = substr($0, i, 2)
        if (inblock) {
          if (d == "*/") { inblock = 0; i += 2 } else i++
          continue
        }
        if (d == "/*") { inblock = 1; out = out " "; i += 2; continue }
        if (d == "//") break
        if (c == "\"" || c == "\047") {
          q = c; out = out q; i++
          while (i <= n) {
            e = substr($0, i, 1)
            if (e == "\\") { i += 2; continue }
            i++
            if (e == q) break
          }
          out = out q
          continue
        }
        out = out c; i++
      }
      print out
    }' "$1"
}

# scan <allowed> <dir>  -> prints file:line:text for each hit; returns 1 when nothing was
# read (an empty population), 2 when there is a hit or a stale entry, 0 when clean.
scan() {
  allowed=$1
  files=$(find "$2" -type f \( -name '*.c' -o -name '*.h' -o -name '*.inc' \) ! -path '*/scale.h' 2>/dev/null)
  [ -n "$files" ] || return 1
  for f in $files; do
    # Numbered by grep, not before it: "64<TAB>*p = 1;" on line 64 is no product.
    strip_comments "$f" | grep -a -n -E -e "$PATTERNS" | sed -e "s|^|$f:|"
  done > "$TMP/hits"
  : > "$TMP/stale"
  printf '%s\n' "$allowed" | while IFS="$TAB" read -r file text; do
    [ -n "$file" ] || continue
    # index(), not a pattern: the text of an entry is code.
    FILE="/$file:" TEXT="$text" awk '
      index($0, ENVIRON["FILE"]) && index($0, ENVIRON["TEXT"]) { used = 1; next }
      { print > (FILENAME ".next") }
      END { exit used ? 0 : 3 }' "$TMP/hits" || printf 'ALLOWED entry matches no line: %s: %s\n' "$file" "$text" >> "$TMP/stale"
    if [ -e "$TMP/hits.next" ]; then mv "$TMP/hits.next" "$TMP/hits"; else : > "$TMP/hits"; fi
  done
  cat "$TMP/hits" "$TMP/stale"
  if [ -s "$TMP/hits" ] || [ -s "$TMP/stale" ]; then
    return 2
  fi
  return 0
}

TAB=$(printf '\t')
TMP=$(mktemp -d) || exit 1
trap 'rm -rf "$TMP"' EXIT

self_test() {
  fx="$TMP/fx"
  mkdir -p "$fx/control" "$fx/empty"
  # The control holds the near misses: other numbers, a capacity, names, comments, and the
  # accessor's own file. Its allowed line is allowed by file and text.
  printf '%s\n' \
    'double f(double a) { return a / 640 + a * 64.5 + a / 0x64; } /* a / 64.0 here is a comment */' \
    'int g(int n) { return n ? n * 2 : 64; } // 1.0 / 64, in a comment' \
    'double h(const S * s) { return glaypaint__used_zoom(s) * GLAY_UNIT_PER_PX; }' \
    'int w(int n) { return bits64 * n; }' > "$fx/control/ok.c"
  printf '%s\n' 'int words(int n) { return (n + 63) / 64; }' > "$fx/control/bits.c"
  printf '%s\n' 'double z(const S * s) { return gmark_css_computed_effective_zoom(s); }' > "$fx/control/scale.h"
  ok="bits.c$TAB(n + 63) / 64"
  scan "$ok" "$fx/control" > /dev/null || { echo "check-scale: SELF-TEST FAILED: the clean control was refused" >&2; return 1; }
  scan "$ok
ok.c${TAB}n / 64" "$fx/control" > /dev/null; rc=$?
  [ $rc -eq 2 ] || { echo "check-scale: SELF-TEST FAILED: a stale entry of ALLOWED did not fail" >&2; return 1; }
  n=0
  for plant in 'double f(const S * s) { return gmark_css_computed_effective_zoom(s); }' \
      'double f(GLAY_Unit u) { return glay_unit_to_raw(u) / 64.0; }' 'double f(double p) { return p*64; }' \
      'double f(double p) { return 64 * p; }' 'double f(void) { return 1.0 / 64; }' \
      'float f(float p) { return p / 64.0f; }' 'double f(double p) { return p + 1.0 / 128; }' '  x = p * 64' \
      'double f(const S * s) { return gmark_css_computed_device_pixel_ratio(s); }'; do
    n=$((n + 1))
    mkdir -p "$fx/p$n"
    printf '%s\n' "$plant" > "$fx/p$n/bad.c"
    out=$(scan '' "$fx/p$n"); rc=$?
    if [ $rc -ne 2 ] || ! printf '%s\n' "$out" | grep -q "bad.c:1"; then
      echo "check-scale: SELF-TEST FAILED: plant $n was not reported by file ($plant)" >&2
      return 1
    fi
  done
  scan '' "$fx/empty" > /dev/null; rc=$?
  [ $rc -eq 1 ] || { echo "check-scale: SELF-TEST FAILED: an empty population did not fail" >&2; return 1; }
  return 0
}

self_test || exit 1
[ "${1:-}" = "--self-test-only" ] && { echo "check-scale: self-test passed"; exit 0; }

out=$(scan "$ALLOWED" src); rc=$?
case $rc in
  0) echo "check-scale: ok"; exit 0 ;;
  1) echo "check-scale: no source files were read under src" >&2; exit 1 ;;
  *) printf '%s\n' "$out" >&2
     echo "check-scale: use glaypaint__used_zoom() for a style's scale and the functions of unit.h for units" >&2
     exit 1 ;;
esac
