#!/bin/bash -e
# The lines of the obot3 code that the host tests run: a table per file, and
# with a directory as its argument an html report in there.
#   coverage.sh [directory for the html report]
# Needs clang and llvm-cov. The lines of the tests themselves are not counted.
here=$(cd "$(dirname "$0")" && pwd)
build=$here/../../build/host-coverage
cmake --preset coverage -S "$here" > /dev/null
cmake --build "$build" > /dev/null
rm -rf "$build/profiles"
ctest --test-dir "$build" --output-on-failure > "$build/ctest.log" || { cat "$build/ctest.log"; exit 1; }
# the tools of the compiler that built it
version=$("$(grep -m1 '^CMAKE_CXX_COMPILER:' "$build/CMakeCache.txt" | cut -d= -f2)" -dumpversion | cut -d. -f1)
tool() { command -v "$1-$version" || command -v "$1"; }
"$(tool llvm-profdata)" merge -o "$build/coverage.profdata" "$build"/profiles/*.profraw
objects=()
for test in "$build"/test_*; do
    [ -x "$test" ] && objects+=(-object "$test")
done
ignore='(/test/|/motorlib/|/usr/)'
"$(tool llvm-cov)" report -instr-profile "$build/coverage.profdata" "${objects[@]}" -ignore-filename-regex "$ignore"
if [ -n "$1" ]; then
    "$(tool llvm-cov)" show -format html -output-dir "$1" -instr-profile "$build/coverage.profdata" "${objects[@]}" -ignore-filename-regex "$ignore" \
        -show-line-counts-or-regions -Xdemangler c++filt > /dev/null
    echo "html report in $1/index.html"
fi
