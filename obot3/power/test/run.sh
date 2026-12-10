#!/bin/bash -e
# Builds the power board's hardware-independent modules and their test for the
# host and runs it, then the radio firmware's boards against stand-in registers.
#   run.sh [compiler] [directory for pictures of the screens]     g++ 14 or newer, default g++
cxx=${1:-g++}
pictures=${2:-}
power=$(cd "$(dirname "$0")/.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
cd "$build"
flags="-std=c++23 -O2 -Wall -Wextra -Werror -fmodules-ts"
modules="frame font aes messages logic screen ina228 dock console queue store"
objects=""
for module in $modules; do
    $cxx $flags -x c++ -c "$power/common/$module.cppm" -o $module.o
    objects="$objects $module.o"
done
$cxx $flags "$power/test/test_power.cpp" $objects -o test_power
./test_power $pictures

# The boards of the radio firmware, started against registers that are variables
# (test/fake/stm32wbaxx.h in place of ST's header): what each writes to its pins and ports
for module in gpio uart spi; do
    $cxx $flags -I "$power/test/fake" -x c++ -c "$power/wba/$module.cppm" -o wba_$module.o
    objects="$objects wba_$module.o"
done
$cxx $flags -I "$power/test/fake" -I "$power/wba" "$power/test/test_boards.cpp" $objects -o test_boards
./test_boards

# The robot's end in Python, for the bench: the same frames, byte for byte
python3 "$power/tools/robot_end.py" --self-test
