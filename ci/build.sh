#!/usr/bin/env bash
#
# The CI build on Linux and macOS: fetches the externals, configures, builds and tests one
# CMake preset, then copies what we ship into dist/ for the job's artifacts.
# ci/build.ps1 does the same on Windows.
#
#   ci/build.sh <preset>        release (Linux) or release-universal (macOS)
#
# Writes dist/ (the app, flipsid-render when the build has one, COPYING) and
# ctest-junit.xml (the test report GitLab shows in merge requests), both at the top of the
# checkout.
#
# The fetch script uses git@gitlab.com: URLs, and CI has no SSH key. Our mirrors are
# public, so in CI ($CI set) git is told to use HTTPS for them instead. Outside CI the git
# config is left alone and the fetch uses your SSH access as usual.
#
# bash 3.2 compatible: macOS runners have no newer bash.

set -euo pipefail

if [ $# -ne 1 ]; then
    echo "usage: ci/build.sh <preset>" >&2
    exit 2
fi
preset="$1"
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

# The time since the start tells how long each step took.
step() {
    echo
    echo ">>> $1 (at ${SECONDS} s)"
}

# --- Externals ------------------------------------------------------------------------

if [ -n "${CI:-}" ]; then
    git config --global url."https://gitlab.com/".insteadOf "git@gitlab.com:"
    # A mirror that stops being public should fail the fetch, not wait for a password.
    export GIT_TERMINAL_PROMPT=0
fi

# Clones restored from the CI cache are moved to their pins here too, and configure checks
# the pins again (flipsid_check_external_pins).
step "fetching externals"
bash lib/fetch_externals.sh

# --- Configure, build, test -----------------------------------------------------------

step "configuring ($preset)"
cmake --preset "$preset"

step "building ($preset)"
cmake --build --preset "$preset"

# Without HVSC, flipsid_hvsc_tests reports Skipped, which doesn't fail the run.
step "testing ($preset)"
ctest --preset "$preset" --output-junit "$root/ctest-junit.xml"

# --- Artifacts ------------------------------------------------------------------------

step "collecting dist/"
build="build/$preset"
rm -rf dist
mkdir dist
cp COPYING dist/

case "$(uname -s)" in
    Darwin)
        cp -R "$build/apps/flipsid/flipSID.app" dist/
        app_binary=dist/flipSID.app/Contents/MacOS/flipSID
        archs="$(lipo -archs "$app_binary")"
        echo "flipSID.app architectures: $archs"
        otool -L "$app_binary"
        case "$preset" in
            *universal*)
                for arch in arm64 x86_64; do
                    case " $archs " in
                        *" $arch "*) ;;
                        *)
                            echo "ci/build.sh: $preset should build arm64 and x86_64, got: $archs" >&2
                            exit 1
                            ;;
                    esac
                done
                ;;
        esac
        ;;
    *)
        cp "$build/apps/flipsid/flipsid" dist/
        app_binary=dist/flipsid
        # Release strips in the link (flipsid_configure_app); catch it if that stops.
        if file "$app_binary" | grep -q "not stripped"; then
            echo "ci/build.sh: $app_binary isn't stripped" >&2
            exit 1
        fi
        # What it needs from the system, for the "distros from ~2020" target.
        objdump -p "$app_binary" | grep NEEDED
        for lib in GLIBC GLIBCXX; do
            echo "newest $lib symbol version: $(objdump -T "$app_binary" | grep -o "${lib}_[0-9.]*" | sort -uV | tail -n 1)"
        done
        ;;
esac

# Not every revision has flipsid-render, and where CMake puts it isn't settled; take it
# from wherever the build wrote it.
render="$(find "$build" -name CMakeFiles -prune -o -type f -name flipsid-render -print -quit)"
if [ -n "$render" ]; then
    cp "$render" dist/
fi

# The binary has to start at all; --version exits before any window or audio device.
"$app_binary" --version

# The size budget is 5 MB per platform (DESIGN §2.5); report it, don't enforce it yet.
echo "dist/:"
find dist -type f | sort | while read -r file; do
    printf '  %10s bytes  %s\n' "$(wc -c <"$file" | tr -d ' ')" "${file#dist/}"
done
