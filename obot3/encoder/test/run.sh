#!/bin/bash -e
# Builds the encoder.ichaus module and its test for the host and runs it.
#   run.sh [compiler]     g++ 14 or newer, default g++
cxx=${1:-g++}
obot3=$(cd "$(dirname "$0")/../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
cd "$build"
flags="-std=c++23 -O2 -Wall -fmodules-ts"
$cxx $flags -x c++ -c "$obot3/encoder/ichaus.cppm" -o ichaus.o
$cxx $flags "$obot3/encoder/test/test_ichaus.cpp" ichaus.o -o test_ichaus
./test_ichaus
