#!/bin/bash -e
# Builds the usb modules and their tests for the host and runs them.
#   run.sh [compiler]     g++ 14 or newer, default g++
cxx=${1:-g++}
obot3=$(cd "$(dirname "$0")/../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
cd "$build"
flags="-std=c++23 -O2 -Wall -fmodules-ts"
for module in usb_control usb_device usb_dfu; do
    $cxx $flags -x c++ -c "$obot3/usb/$module.cppm" -o $module.o
done
$cxx $flags "$obot3/usb/test/test_usb.cpp" usb_control.o usb_device.o -o test_usb
$cxx $flags "$obot3/usb/test/test_dfu.cpp" usb_control.o usb_dfu.o -o test_dfu
./test_usb
./test_dfu
