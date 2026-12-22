#!/bin/bash
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io Layout Paint.
#
# Ghoti.io Layout Paint is free software: you can redistribute it and/or modify it
# under the terms of the GNU Lesser General Public License version 3 as
# published by the Free Software Foundation.
#
# Ghoti.io Layout Paint is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
# or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
# License for more details.
#
# You should have received a copy of the GNU Lesser General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
#
# Show that the pixel gate sees each planted defect of tools/plants/PLANTS.
#
#   PREFIX=<install prefix of the dependencies> PKG_CONFIG_PATH=... tools/check-plants.sh [PLANT...]
#
# For each plant: a scratch copy of the library is edited as the plant says (the edit is applied only when its text occurs exactly
# once), rebuilt, and the plant's case rendered and scored. The case must fail there. A scratch copy that is not edited is the
# control: the same case must pass in it, or the failure proves nothing about the plant. Not part of `make test`, which runs
# tools/check-plant-anchors.py instead: this builds the renderer once per plant.
set -u
here="$(cd "$(dirname "$0")/.." && pwd)"
: "${PREFIX:?PREFIX is the install prefix of the libraries layout-paint is built against}"
scratch="$(mktemp -d)"
trap 'rm -rf "$scratch"' EXIT
only=("$@")
status=0
seen=0

# A case written "golden:NAME" is held to its row of GOLDENS.tsv too: for a defect smaller than what the pictures of a browser can
# tell apart.
score() { # dir case -> prints the verdict word of the pixel score of that case in that scratch copy
  local dir="$1" case="${2#golden:}" goldens=()
  [[ "$2" == golden:* ]] && goldens=(--goldens)
  (cd "$dir" && LD_LIBRARY_PATH="$PREFIX/lib/ghoti.io:$PREFIX/lib:${LD_LIBRARY_PATH:-}" python3 -I tools/pixels/check.py score \
      --compare build/linux/release/apps/tools/compare --render build/linux/release/apps/tools/render --fonts third_party/fonts "${goldens[@]}" "$case" 2>&1 \
      | awk -v c="$case" '$2 == c {v = $1} $1 == "pixel-score:" && $2 == "golden" {moved = 1} END {print v == "" ? "NONE" : moved ? "MOVED" : v}')
}

build() { # dir -> rebuilds the renderer and the comparator
  (cd "$1" && make -j"$(nproc)" PREFIX="$PREFIX" build/linux/release/apps/tools/render build/linux/release/apps/tools/compare >"$1/build.log" 2>&1)
}

while IFS=$'\t' read -r name case source old new; do
  [[ -z "$name" || "$name" == \#* ]] && continue
  if [ ${#only[@]} -gt 0 ] && [[ ! " ${only[*]} " == *" $name "* ]]; then continue; fi
  seen=$((seen + 1))
  copy="$scratch/$name"
  mkdir -p "$copy"
  (cd "$here" && tar --exclude=.git --exclude=third_party/specs --exclude=third_party/wpt --exclude=./build -cf - .) | (cd "$copy" && tar -xf -)
  if ! build "$copy"; then echo "check-plants: $name: the control copy did not build (see $copy/build.log)"; status=1; continue; fi
  control="$(score "$copy" "$case")"
  if [ "$control" != "PASS" ]; then echo "check-plants: $name: the control (unedited) copy gives $control for $case, not PASS"; status=1; continue; fi
  if ! python3 -I - "$copy/$source" "$old" "$new" <<'PY'
import sys
path, old, new = sys.argv[1:4]
def un(t):
    out, i = [], 0
    while i < len(t):
        if t[i] == "\\" and i + 1 < len(t):
            out.append({"n": "\n", "t": "\t", "\\": "\\"}.get(t[i + 1], "\\" + t[i + 1])); i += 2
        else:
            out.append(t[i]); i += 1
    return "".join(out)
old, new = un(old), un(new)
text = open(path, encoding="utf-8").read()
if text.count(old) != 1:
    sys.exit("the anchor occurs %d times" % text.count(old))
open(path, "w", encoding="utf-8").write(text.replace(old, new))
PY
  then echo "check-plants: $name: the edit did not apply exactly once"; status=1; continue; fi
  if ! build "$copy"; then verdict="BUILD-FAILED"; else verdict="$(score "$copy" "$case")"; fi
  if [ "$verdict" = "BUILD-FAILED" ]; then
    echo "check-plants: $name: the copy with the defect does not build, which proves nothing about the gate"; status=1
  elif [ "$verdict" = "PASS" ] || [ "$verdict" = "PENDING" ]; then
    echo "check-plants: $name: $case still gives $verdict with the defect planted: the gate cannot see it"; status=1
  else
    echo "check-plants: $name: $case gives $verdict with the defect planted (PASS without it)"
  fi
  rm -rf "$copy"
done < "$here/tools/plants/PLANTS"
if [ "$seen" -eq 0 ]; then echo "check-plants: no plant was run"; status=1; fi
exit $status
