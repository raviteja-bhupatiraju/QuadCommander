#!/bin/sh
# Runs the release build (building it first if needed). Extra arguments are passed through,
# e.g.  ./run.sh ~/Documents ~/Downloads
cd "$(dirname "$0")"
[ -x build/release/src/app/quadcommander ] || ./build.sh || exit 1
exec build/release/src/app/quadcommander "$@"
