#!/bin/sh
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io Layout Paint.
#
# Ghoti.io Layout Paint is free software: you can redistribute it and/or modify
# it under the terms of the GNU Lesser General Public License version 3 as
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
# Fetch the web-platform-tests painting directories (tools/wpt/DIRS, and what their pages load) at the commit of
# tools/wpt/COMMIT into third_party/wpt, which is not tracked. Usage, from the library's root: tools/wpt/fetch.sh
set -eu

here=$(dirname "$0")
want=$(cat "$here/COMMIT")
wpt=third_party/wpt
# A checkout has the files of every directory above the ones that are named, so `directory/.` is not named.
dirs="$(grep '^[^#[]' "$here/DIRS" | grep -v '/\.$') css/reference css/support css/fonts css/CSS2/reference css/CSS2/support svg/animations/support quirks/reference common fonts images"

if [ -d "$wpt/.git" ] && [ "$(git -C "$wpt" rev-parse HEAD 2>/dev/null)" = "$want" ]; then
	# shellcheck disable=SC2086
	git -C "$wpt" sparse-checkout set --skip-checks $dirs
	printf 'fetch   wpt: already at %s\n' "$want"
	exit 0
fi
printf 'fetch   wpt @ %s\n' "$want"
mkdir -p "$wpt"
git -C "$wpt" init --quiet
git -C "$wpt" remote add origin https://github.com/web-platform-tests/wpt.git 2>/dev/null || true
git -C "$wpt" sparse-checkout init --cone
# shellcheck disable=SC2086
git -C "$wpt" sparse-checkout set --skip-checks $dirs
git -C "$wpt" fetch --quiet --depth 1 --filter=blob:none origin "$want"
git -C "$wpt" checkout --quiet --detach FETCH_HEAD
[ "$(git -C "$wpt" rev-parse HEAD)" = "$want" ] || { echo "fetch: the checkout is not at the pinned commit" >&2; exit 1; }
