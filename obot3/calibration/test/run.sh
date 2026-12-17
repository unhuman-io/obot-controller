#!/bin/bash -e
# Builds the calibration module and its test for the host and runs it.
#   run.sh [compiler]     g++ 14 or newer, default g++
cxx=${1:-g++}
obot3=$(cd "$(dirname "$0")/../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
cd "$build"
flags="-std=c++23 -O2 -Wall -fmodules-ts"
$cxx $flags -x c++ -c "$obot3/calibration/calibration.cppm" -o calibration.o
$cxx $flags "$obot3/calibration/test/test_calibration.cpp" calibration.o -o test_calibration
./test_calibration
