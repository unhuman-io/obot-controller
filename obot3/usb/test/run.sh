#!/bin/bash -e
# Builds the usb.device module and its test for the host and runs it.
#   run.sh [compiler]     g++ 14 or newer, default g++
cxx=${1:-g++}
obot3=$(cd "$(dirname "$0")/../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
cd "$build"
flags="-std=c++23 -O2 -Wall -fmodules-ts"
$cxx $flags -x c++ -c "$obot3/usb/usb_device.cppm" -o usb_device.o
$cxx $flags "$obot3/usb/test/test_usb.cpp" usb_device.o -o test_usb
./test_usb
