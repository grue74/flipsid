#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# Fetch or verify flipSID's external dependencies under lib/.
#
#   fetch_externals.sh           clone missing repos and move existing ones to their pinned ref
#   fetch_externals.sh --ssh     the same over SSH (git@gitlab.com:...) instead of HTTPS. HTTPS
#                                is the default so anyone can fetch without a gitlab account or
#                                key; --ssh is for maintainers. It also converts the checkouts
#                                that already exist, so all of lib/ is on one scheme. Can be set
#                                as EXT_SSH=1 too.
#   fetch_externals.sh --https   the reverse: puts every existing gitlab checkout back on HTTPS.
#                                A bare run clones new repos over HTTPS but leaves the remotes of
#                                existing checkouts alone; only an explicit --ssh/--https converts.
#   fetch_externals.sh --check   quick check that every expected clone exists (no network)
#   fetch_externals.sh -h        show this help
#
# Each row is "dir|git-url|ref". The ref (a tag or a commit) pins the version; bump it here
# to update a library, and keep fetch_externals.cmd in sync. Wrapper CMake targets for the
# libraries live in cmake/<lib>/ next to this script (tracked).
#
# Repos come from our own mirrors in gitlab.com/dahliazone/pc/extlib so a library stays
# available if its authors delete or move it. A new library or version gets mirrored there
# first.
#
set -euo pipefail
SELF="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/$(basename "${BASH_SOURCE[0]}")"
cd "$(dirname "$SELF")"   # always operate relative to lib/
# lib/ sits inside the flipSID repo. Without a ceiling, `git -C <dir>` on a directory that
# isn't a clone (e.g. left empty by an interrupted clone) would find and change flipSID's
# own repo: its origin URL, tags and checked-out commit.
export GIT_CEILING_DIRECTORIES="$(pwd -P)"

REPOS=(
	"SDL3|https://gitlab.com/dahliazone/pc/extlib/SDL3.git|release-3.4.16"
	"ocornut-imgui|https://gitlab.com/dahliazone/pc/extlib/ocornut-imgui-mirror.git|v1.92.9b-docking"
	# ImPlot's v1.0 predates its fix for ImGui 1.92.7's AddRect() signature, so pin the
	# commit (master, 2026-09-18).
	"implot|https://gitlab.com/dahliazone/pc/extlib/epezent-implot.git|09e2ba71766e25d88053a2173936c9d1043bae42"
	"miniaudio|https://gitlab.com/dahliazone/pc/extlib/mackron-miniaudio.git|0.11.25"
	"yyjson|https://gitlab.com/dahliazone/pc/extlib/ibireme-yyjson.git|0.13.0"
	"libebur128|https://gitlab.com/dahliazone/pc/extlib/jiixyj-libebur128.git|v1.2.6"
	"libsidplayfp|https://gitlab.com/dahliazone/pc/extlib/libsidplayfp.git|v3.1.1"
	# reSIDfp, a separate library since libsidplayfp 3.0.
	"libresidfp|https://gitlab.com/dahliazone/pc/extlib/libresidfp.git|v1.2.2"
	# Classic reSID 1.0 (VICE's, as used by libsidplayfp 2.16.1). No tags upstream, so pin
	# the commit.
	"resid|https://gitlab.com/dahliazone/pc/extlib/vice-redit.git|3bf8eff22bc81743d2d5fa089eaf2414bf3ed6e4"
	# Antti Lankila's original resid-fp (Engine::Lankila), from libsidplayfp's 0.1.1 tag:
	# a second clone of the same mirror, at an old tag.
	"residfp-2011|https://gitlab.com/dahliazone/pc/extlib/libsidplayfp.git|0.1.1"
	# reSIDfp-grue (Engine::Grue): VICE's libresidfp 1.3.0a with Grue's 6581/8580 chip
	# work, split out of the VICE fork (vice/src/lib/libresidfp) with its history. No tags,
	# so pin the commit.
	"residfp-grue|https://gitlab.com/dahliazone/pc/extlib/residfp-grue.git|98361dbf4ad9025ddfd9581231e6e865a5b07d69"
	"doctest|https://gitlab.com/dahliazone/pc/extlib/doctest.git|v2.5.2"
	# USB access for the HardSID 4U (DESIGN §7.3).
	"libusb|https://gitlab.com/dahliazone/pc/extlib/libusb.git|v1.0.30"
	"trompeloeil|https://gitlab.com/dahliazone/pc/extlib/trompeloeil.git|v49"
	# Unpacking HVSC's 7z releases (DESIGN §8.1): libarchive's 7z reader, and liblzma
	# from xz for its LZMA.
	"libarchive|https://gitlab.com/dahliazone/pc/extlib/libarchive.git|v3.8.9"
	"xz|https://gitlab.com/dahliazone/pc/extlib/tukaani-project-xz.git|v5.8.4"
	# Font rasterizing with hinting, through ImGui's misc/freetype loader (DESIGN §5.5).
	# The mirror is of gitlab.freedesktop.org/freetype/freetype (GitHub's is a mirror too).
	"freetype|https://gitlab.com/dahliazone/pc/extlib/freetype.git|VER-2-15-0"
)

EXPECTED_DIRS=(SDL3 ocornut-imgui implot miniaudio yyjson libebur128 libsidplayfp libresidfp resid residfp-2011 residfp-grue libusb doctest trompeloeil libarchive xz freetype)

usage() { sed -n '/^#!/d; /^set /q; s/^# \{0,1\}//p' "$SELF"; }

# Leading options: the scheme (see usage above).
while [[ $# -gt 0 ]]; do
	case "$1" in
		--ssh) shift; EXT_SSH=1; EXT_SCHEME=ssh ;;
		--https) shift; EXT_SSH=0; EXT_SCHEME=https ;;
		*) break ;;
	esac
done

# The two forms of a gitlab.com URL. In variables: bash 3.2 (macOS) keeps the backslashes of
# an escaped "/" in a ${var/x/y} replacement.
GL_HTTPS="https://gitlab.com/"
GL_SSH="git@gitlab.com:"

# HTTPS is the default so a fresh clone works for anyone. SSH rewrites the same gitlab.com
# repositories to their SSH form, which maintainers need in order to push.
if [[ "${EXT_SSH:-0}" == "1" ]]; then
	echo "flipSID: using SSH remotes (git@gitlab.com:) for externals"
	for _i in "${!REPOS[@]}"; do
		REPOS[$_i]="${REPOS[$_i]//"$GL_HTTPS"/$GL_SSH}"
	done
	unset _i
fi

case "${1:-}" in
	--check)
		missing=()
		for dir in "${EXPECTED_DIRS[@]}"; do
			[[ -e "$dir/.git" ]] || missing+=("lib/$dir")
		done
		if (( ${#missing[@]} )); then
			echo "Missing ${#missing[@]}/${#EXPECTED_DIRS[@]} external(s): ${missing[*]}" >&2
			echo "Run lib/fetch_externals.sh to fetch them." >&2
			exit 1
		fi
		echo "All ${#EXPECTED_DIRS[@]} externals present."
		exit 0
		;;
	-h|--help) usage; exit 0 ;;
	"") ;;
	*) echo "fetch_externals.sh: unknown option '$1' (try --check or --help)" >&2; exit 2 ;;
esac

# The same gitlab.com repository over either scheme, for comparing remotes.
as_https() { local url="$1"; printf '%s' "${url/#"$GL_SSH"/$GL_HTTPS}"; }

# Keep every checkout's origin on the scheme this run asked for. The transport is otherwise
# decided once, at clone time, and then sticks: a lib/ cloned over SSH keeps asking for a
# gitlab key on a later anonymous run, and an HTTPS checkout can't push. Only an explicit
# --ssh/--https converts: a bare run mustn't take a maintainer's SSH remotes away. Only
# gitlab.com remotes are rewritten, and one already on the scheme isn't touched.
normalize_remotes() {
	[[ -n "${EXT_SCHEME:-}" ]] || return 0
	local d url want
	for d in */; do
		d="${d%/}"
		[[ -e "$d/.git" ]] || continue
		url="$(git -C "$d" remote get-url origin 2>/dev/null || true)"
		[[ -n "$url" ]] || continue
		if [[ "$EXT_SCHEME" == "ssh" ]]; then
			want="${url/#"$GL_HTTPS"/$GL_SSH}"
		else
			want="$(as_https "$url")"
		fi
		if [[ "$want" != "$url" ]]; then
			git -C "$d" remote set-url origin "$want"
			echo "  $d: origin -> $want"
		fi
	done
}

# gitlab.com (behind Cloudflare) resets SSH connections when too many clones hit it at
# once, so fetch in batches of at most MAX_JOBS.
MAX_JOBS="${MAX_JOBS:-4}"
if [[ ! "$MAX_JOBS" =~ ^[1-9][0-9]*$ ]]; then
	echo "fetch_externals.sh: MAX_JOBS must be a positive integer, got '$MAX_JOBS'" >&2
	exit 2
fi

echo "flipSID: fetching externals (parallel)..."
normalize_remotes

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

# Transient SSH resets are common; retry a few times.
git_retry() {
	local tries=0
	until "$@"; do
		tries=$((tries + 1))
		[ "$tries" -ge 3 ] && return 1
		echo "  (attempt $tries failed; retrying in $((tries * 2))s...)"
		sleep $((tries * 2))
	done
}

fetch_one() {
	local dir url ref
	IFS='|' read -r dir url ref <<< "$1"
	if [[ -e "$dir/.git" ]]; then
		# Follow a repointed URL (e.g. upstream -> our GitLab mirror), whatever its scheme;
		# the same repository over the other scheme is normalize_remotes()'s to change.
		local current
		current="$(git -C "$dir" remote get-url origin 2>/dev/null || true)"
		if [[ "$(as_https "$current")" != "$(as_https "$url")" ]]; then
			git -C "$dir" remote set-url origin "$url"
		fi
		echo "updating $dir -> $ref"
		git_retry git -C "$dir" fetch --quiet --tags origin
	else
		if [[ -d "$dir" ]]; then
			if [[ -n "$(ls -A "$dir")" ]]; then
				echo "lib/$dir exists but isn't a git clone; move it away and run again" >&2
				return 1
			fi
			rmdir "$dir"   # left empty by an interrupted clone
		fi
		echo "cloning $dir @ $ref"
		# LF whatever the user's git config: lib/cmake's patches and hashes match LF text
		# (the CMake wrappers also normalise; this keeps the clones clean).
		git_retry git clone --quiet -c core.autocrlf=false "$url" "$dir"
	fi
	git -C "$dir" -c advice.detachedHead=false checkout --quiet "$ref"
	echo "$dir: $(git -C "$dir" describe --tags --always)"
}

fail=0
i=0
n=${#REPOS[@]}
while [ "$i" -lt "$n" ]; do
	pids=() logs=() names=()
	j=0
	while [ "$j" -lt "$MAX_JOBS" ] && [ "$i" -lt "$n" ]; do
		item="${REPOS[$i]}"
		log="$tmp/$i.log"
		fetch_one "$item" >"$log" 2>&1 &
		pids+=("$!"); logs+=("$log"); names+=("${item%%|*}")
		i=$((i + 1)); j=$((j + 1))
	done
	for k in "${!pids[@]}"; do
		if wait "${pids[$k]}"; then st="ok"; else st="FAILED"; fail=1; fi
		printf -- '--- %s: %s ---\n' "${names[$k]}" "$st"
		cat "${logs[$k]}"
	done
done

(( fail == 0 )) || { echo "flipSID: one or more fetches FAILED (see above)" >&2; exit 1; }
echo "flipSID: all done"
