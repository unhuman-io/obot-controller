#!/bin/bash -e
# clang-tidy over the obot3 code as the host build has it, with the checks of
# obot3/.clang-tidy. A warning is an error.
#   tidy.sh [file name pattern]
# The unit tests that were there before this check are left out: their own
# lines are not what it is for, and so are the standard library's own modules. The code that they test is looked at through
# the modules and the tests of obot3/test.
# clang-tidy has to be of the version of the clang that builds the modules.
here=$(cd "$(dirname "$0")" && pwd)
build=$here/../../build/host-tidy
cmake --preset tidy -S "$here" > /dev/null
cmake --build "$build" > /dev/null
version=$("$(grep -m1 '^CMAKE_CXX_COMPILER:' "$build/CMakeCache.txt" | cut -d= -f2)" -dumpversion | cut -d. -f1)
run=$(command -v "run-clang-tidy-$version" || command -v run-clang-tidy)
tidy=$(command -v "clang-tidy-$version" || command -v clang-tidy)
"$tidy" --version | grep version
"$run" -clang-tidy-binary "$tidy" -quiet -p "$build" "${1:-^.*/obot3/(?!(control|usb|encoder|calibration)/test/).*$}" > "$build/tidy.log" 2>&1 || true
if grep -E "(warning|error):" "$build/tidy.log"; then
    echo
    echo "clang-tidy: the full output is in $build/tidy.log"
    exit 1
fi
echo "clang-tidy: nothing found in $(grep -c '"file"' "$build/compile_commands.json") files"
