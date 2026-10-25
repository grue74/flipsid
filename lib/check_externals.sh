#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise


####################################################################
# Script by mzabriskie: https://gist.github.com/mzabriskie/6631607 #
# and fixes by CycleMost                                           #
# Parallelization by Claude                                        #
# Thanks!                                                          #
####################################################################
#
# Report the git status of every sub-directory of DIR (default: cwd).
#
# Each directory is checked concurrently, but every job's output is buffered to a
# temp log and printed in the original (sorted glob) directory order, so the output
# is deterministic regardless of which "git status" finishes first.

set -u

dir="${1:-$(pwd)}"

# Make sure the glob ends up matching the sub-directories of "$dir".
if [[ $dir != */ ]]; then
	dir="$dir/*"
else
	dir="$dir*"
fi

# ANSI colours
magenta=$'\033[0;35m'
red=$'\033[0;31m'
reset=$'\033[0m'

# Report on a single directory to stdout (captured to a log by the caller).
check_one() {
	local f="$1" status mod=0
	printf '%s%s%s\n' "$magenta" "$f" "$reset"

	if [ -d "$f/.git" ]; then
		status="$(cd "$f" && git status)"

		if echo "$status" | grep -q modified; then
			mod=1; printf '%s%s%s\n' "$red" "Modified files" "$reset"
		fi
		if echo "$status" | grep -q 'Your branch is ahead'; then
			mod=1; printf '%s%s%s\n' "$red" "Unpushed commit" "$reset"
		fi
		if echo "$status" | grep -q Untracked; then
			mod=1; printf '%s%s%s\n' "$red" "Untracked files" "$reset"
		fi

		[ $mod -eq 0 ] && echo "Nothing to commit"
	else
		echo "Not a git repository"
	fi
	echo
}

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

# Launch a job per directory; remember pids/logs in glob order.
pids=() logs=()
i=0
for f in $dir; do
	[ -d "$f" ] || continue
	check_one "$f" >"$tmp/$i.log" 2>&1 &
	pids+=("$!"); logs+=("$tmp/$i.log")
	i=$((i + 1))
done

# Print each job's output in the original order (waiting on each in turn).
for idx in "${!pids[@]}"; do
	wait "${pids[$idx]}"
	cat "${logs[$idx]}"
done
