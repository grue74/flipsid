#!/bin/bash
#
# Fetch or verify flipSID's external dependencies under lib/.
#
#   fetch_externals.sh           clone missing repos and move existing ones to their pinned ref
#   fetch_externals.sh --check   quick check that every expected dir exists (no network)
#   fetch_externals.sh -h        show this help
#
# Each row is "dir|git-url|ref". The ref (a tag or a commit) pins the version; bump it here
# to update a library, and keep fetch_externals.cmd in sync. Wrapper CMake targets for the
# libraries live in ../third_party/<lib>/.
#
# Repos should come from our own mirrors in gitlab.com/dahliazone/pc/extlib so a library
# stays available if its authors delete or move it. Rows still on upstream are marked TODO.
#
set -euo pipefail
SELF="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/$(basename "${BASH_SOURCE[0]}")"
cd "$(dirname "$SELF")"   # always operate relative to lib/

REPOS=(
	# TODO: mirror to dahliazone/pc/extlib/SDL3 (mirror lacks 3.x tags) and repoint.
	"SDL3|https://github.com/libsdl-org/SDL.git|release-3.4.16"
	# TODO: mirror to dahliazone/pc/extlib/ocornut-imgui (mirror lacks docking + tags) and repoint.
	"ocornut-imgui|https://github.com/ocornut/imgui.git|v1.92.9b-docking"
	# TODO: mirror to dahliazone/pc/extlib/miniaudio and repoint.
	"miniaudio|https://github.com/mackron/miniaudio.git|0.11.25"
	# TODO: mirror to dahliazone/pc/extlib/yyjson and repoint.
	"yyjson|https://github.com/ibireme/yyjson.git|0.13.0"
	# TODO: mirror to dahliazone/pc/extlib/libebur128 and repoint.
	"libebur128|https://github.com/jiixyj/libebur128.git|v1.2.6"
	# TODO: mirror to dahliazone/pc/extlib/libsidplayfp and repoint.
	"libsidplayfp|https://github.com/libsidplayfp/libsidplayfp.git|v3.1.1"
	# reSIDfp, a separate library since libsidplayfp 3.0.
	# TODO: mirror to dahliazone/pc/extlib/libresidfp and repoint.
	"libresidfp|https://github.com/libsidplayfp/libresidfp.git|v1.2.2"
	# Classic reSID 1.0 (VICE's, as used by libsidplayfp 2.16.1). No tags upstream, so pin
	# the commit. TODO: mirror to dahliazone/pc/extlib/resid and repoint.
	"resid|https://github.com/libsidplayfp/resid.git|3bf8eff22bc81743d2d5fa089eaf2414bf3ed6e4"
	"doctest|git@gitlab.com:dahliazone/pc/extlib/doctest.git|v2.5.2"
	"trompeloeil|git@gitlab.com:dahliazone/pc/extlib/trompeloeil.git|v49"
)

EXPECTED_DIRS=(SDL3 ocornut-imgui miniaudio yyjson libebur128 libsidplayfp libresidfp resid doctest trompeloeil)

usage() { sed -n '/^#!/d; /^set /q; s/^# \{0,1\}//p' "$SELF"; }

case "${1:-}" in
	--check)
		missing=()
		for dir in "${EXPECTED_DIRS[@]}"; do
			[[ -d "$dir" ]] || missing+=("lib/$dir")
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

echo "flipSID: fetching externals (parallel)..."

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

# gitlab.com (behind Cloudflare) resets SSH connections when too many clones hit it at
# once, so fetch in batches of at most MAX_JOBS.
MAX_JOBS="${MAX_JOBS:-4}"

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
	if [[ ! -d "$dir" ]]; then
		echo "cloning $dir @ $ref"
		git_retry git clone --quiet "$url" "$dir"
	else
		# Follow a repointed URL (e.g. upstream -> our GitLab mirror).
		git -C "$dir" remote set-url origin "$url"
		echo "updating $dir -> $ref"
		git_retry git -C "$dir" fetch --quiet --tags origin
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
