#!/bin/sh
#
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
# Put the fonts the tests and the corpus set text in into third_party/fonts/:
# every file tools/fonts/FONTS names, checked against the SHA-256 it pins
# there (the same bytes tools/pixels/PINS names, so the browsers' recordings
# and our renderer are set in one font).
#
# A `wpt:PATH` file is PATH in web-platform-tests/wpt at the commit in
# tools/fonts/WPT_COMMIT: copied from WPT_DIR, a checkout of that commit, when
# one is given, and fetched from that commit otherwise. A `repo:PATH` file is
# copied from this repository. third_party/ is excluded by .gitignore. A file
# that does not hash as pinned is removed and the script fails, naming it. A
# file already there that hashes as pinned is kept, so this needs no network
# once it has run.
#
# Usage:  tools/fonts/fetch.sh [WPT_DIR]

set -eu

root=$(cd "$(dirname "$0")/../.." && pwd)
dest="$root/third_party/fonts"
commit=$(cat "$root/tools/fonts/WPT_COMMIT")
gfcf=$(cat "$root/tools/fonts/GFCF_COMMIT")
wpt=${1:-}

hash_of() {
	sha256sum "$1" | cut -d' ' -f1
}

mkdir -p "$dest"
grep -v '^#' "$root/tools/fonts/FONTS" | grep -v '^$' | while IFS='	' read -r name family want source license; do
	file="$dest/$name"
	if [ -f "$file" ] && [ "$(hash_of "$file")" = "$want" ]; then
		printf 'have    %s\n' "$name"
		continue
	fi
	rm -f "$file.partial"
	case "$source" in
	repo:*)
		printf 'copy    %s from %s\n' "$name" "${source#repo:}"
		cp "$root/${source#repo:}" "$file.partial"
		;;
	wpt:*)
		if [ -n "$wpt" ]; then
			printf 'copy    %s from %s\n' "$name" "$wpt/${source#wpt:}"
			cp "$wpt/${source#wpt:}" "$file.partial"
		else
			printf 'fetch   %s @ %s\n' "$name" "$commit"
			curl -fsSL -o "$file.partial" "https://raw.githubusercontent.com/web-platform-tests/wpt/$commit/${source#wpt:}"
		fi
		;;
	gfcf:*)
		printf 'fetch   %s @ %s\n' "$name" "$gfcf"
		curl -fsSL -o "$file.partial" "https://raw.githubusercontent.com/googlefonts/color-fonts/$gfcf/${source#gfcf:}"
		;;
	https:*)
		printf 'fetch   %s\n' "$name"
		curl -fsSL -o "$file.partial" "$source"
		;;
	*)
		printf '%s: the source %s is not wpt:, gfcf:, repo: or https:\n' "$name" "$source" >&2
		exit 1
		;;
	esac
	got=$(hash_of "$file.partial")
	if [ "$got" != "$want" ]; then
		rm -f "$file.partial"
		printf '%s: SHA-256 %s, pinned %s\n' "$name" "$got" "$want" >&2
		exit 1
	fi
	mv "$file.partial" "$file"
done
