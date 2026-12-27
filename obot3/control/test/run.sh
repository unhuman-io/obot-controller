#!/bin/bash -e
# Builds the control modules and their tests for the host and runs them.
#   run.sh [compiler]     g++ 14 or newer, default g++
cxx=${1:-g++}
obot3=$(cd "$(dirname "$0")/../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
cd "$build"
flags="-std=c++23 -O2 -Wall -fmodules-ts -I $obot3"
for module in latest control_fun sincos foc motor_controller clock supervisor winding zero_check; do
    $cxx $flags -x c++ -c "$obot3/control/$module.cppm" -o $module.o
done
$cxx $flags "$obot3/control/test/test_control.cpp" latest.o control_fun.o sincos.o foc.o motor_controller.o -o test_control
$cxx $flags "$obot3/control/test/test_clock.cpp" latest.o clock.o -o test_clock
$cxx $flags "$obot3/control/test/test_supervisor.cpp" supervisor.o -o test_supervisor
$cxx -std=c++23 -O2 -Wall -I "$obot3/control" "$obot3/control/test/test_recorder.cpp" -o test_recorder
$cxx $flags "$obot3/control/test/test_winding.cpp" winding.o sincos.o -o test_winding
$cxx $flags "$obot3/control/test/test_zero_check.cpp" zero_check.o winding.o sincos.o -o test_zero_check
./test_control
./test_clock
./test_supervisor
./test_winding
./test_zero_check
./test_recorder
