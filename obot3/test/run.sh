#!/bin/bash -e
# Builds the host tests of the obot3 code with cmake and runs them.
#   run.sh [preset, default sanitize] [cmake options...]
# The presets are in CMakePresets.json here:
#   gcc             as the run.sh scripts next to the older tests build them
#   firmware-math   with the floating point options of the firmware
#   sanitize        clang with the address and undefined behavior sanitizers
# README.md has the rest: coverage.sh, tidy.sh, fuzz/run.sh.
here=$(cd "$(dirname "$0")" && pwd)
preset=${1:-sanitize}
shift || true
cmake --preset "$preset" -S "$here" "$@" > /dev/null
cmake --build "$here/../../build/host-$preset"
ctest --test-dir "$here/../../build/host-$preset" --output-on-failure
