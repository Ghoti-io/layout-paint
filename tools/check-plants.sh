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
# One scratch copy of the library is built. For each plant the copy is edited as the plant says (the edit is applied only when its
# text occurs exactly once), rebuilt, and the plant's case rendered and scored: the case must fail there. Then the source is put
# back as it was, and is built again with the next plant's. The copy before any edit is the control: a plant's case must pass in it,
# or the failure proves nothing about the plant. SHARD=I/N runs every N-th plant from the I-th (1 to N), so N runs side by
# side go through the list once. Not part of `make test`, which runs tools/check-plant-anchors.py instead: this builds the
# renderer once per plant.
set -u
here="$(cd "$(dirname "$0")/.." && pwd)"
: "${PREFIX:?PREFIX is the install prefix of the libraries layout-paint is built against}"
scratch="$(mktemp -d)"
trap 'rm -rf "$scratch"' EXIT
only=("$@")
status=0
seen=0

# The case "page-check" is make check-page, for what no picture shows (the characters beside the runs).
# A case written "golden:NAME" is held to its row of GOLDENS.tsv too: for a defect smaller than what the pictures of a browser can
# tell apart.
score() { # dir case -> prints the verdict word of the pixel score of that case in that scratch copy
  local dir="$1" case="${2#golden:}" goldens=()
  [[ "$2" == golden:* ]] && goldens=(--goldens)
  if [ "$case" = page-check ]; then
    (cd "$dir" && make -s PREFIX="$PREFIX" check-page >"$dir/page.log" 2>&1) && echo PASS || echo FAIL
    return
  fi
  # The copy's own library ahead of the prefix's, which may hold an unedited one.
  (cd "$dir" && LD_LIBRARY_PATH="$dir/build/linux/release/apps:$PREFIX/lib/ghoti.io:$PREFIX/lib:${LD_LIBRARY_PATH:-}" python3 -I tools/pixels/check.py score \
      --compare build/linux/release/apps/tools/compare --render build/linux/release/apps/tools/render --fonts third_party/fonts "${goldens[@]}" "$case" 2>&1 \
      | awk -v c="$case" '$2 == c {v = $1} $1 == "pixel-score:" && $2 == "golden" {moved = 1} END {print v == "" ? "NONE" : moved ? "MOVED" : v}')
}

build() { # dir -> rebuilds the renderer and the comparator
  (cd "$1" && make -j"$(nproc)" PREFIX="$PREFIX" build/linux/release/apps/tools/render build/linux/release/apps/tools/compare \
      build/linux/release/apps/tools/pagecheck >"$1/build.log" 2>&1)
}

shard="${SHARD:-1/1}"
if ! [[ "$shard" =~ ^([0-9]+)/([0-9]+)$ ]] || [ "${BASH_REMATCH[1]}" -lt 1 ] || [ "${BASH_REMATCH[1]}" -gt "${BASH_REMATCH[2]}" ]; then
  echo "check-plants: SHARD is I/N with I from 1 to N, not $shard"; exit 2
fi
shard_at="${BASH_REMATCH[1]}" shard_of="${BASH_REMATCH[2]}"

copy="$scratch/copy"
mkdir -p "$copy"
(cd "$here" && tar --exclude=.git --exclude=third_party/specs --exclude=third_party/wpt --exclude=./build -cf - .) | (cd "$copy" && tar -xf -)
if ! build "$copy"; then echo "check-plants: the control copy did not build:"; tail -5 "$copy/build.log"; exit 1; fi

# Every case is scored in the control before anything is edited.
declare -A control
number=0
plants=()
while IFS= read -r row; do
  IFS=$'\t' read -r name case _ <<< "$row"
  [[ -z "$name" || "$name" == \#* ]] && continue
  if [ ${#only[@]} -gt 0 ] && [[ ! " ${only[*]} " == *" $name "* ]]; then continue; fi
  number=$((number + 1))
  [ $(((number - 1) % shard_of)) -eq $((shard_at - 1)) ] || continue
  plants+=("$row")
  [ -n "${control[$case]:-}" ] || control[$case]="$(score "$copy" "$case")"
done < "$here/tools/plants/PLANTS"

for row in "${plants[@]}"; do
  IFS=$'\t' read -r name case source old new <<< "$row"
  seen=$((seen + 1))
  if [ "${control[$case]}" != "PASS" ]; then echo "check-plants: $name: the control (unedited) copy gives ${control[$case]} for $case, not PASS"; status=1; continue; fi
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
  cat "$here/$source" > "$copy/$source"   # written now, so newer than what the defect was built into
done
if [ "$seen" -eq 0 ]; then echo "check-plants: no plant was run"; status=1; fi
exit $status
