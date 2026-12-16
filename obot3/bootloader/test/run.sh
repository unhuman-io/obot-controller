#!/bin/sh
# usage: run.sh [compiler]
# The bootloaders' common parts on the PC (no hardware, no cross compiler): the loader, the
# serial framing and the passing on (test_bootloader.cpp), and then scripts/load_can.py loading a
# file into a node that is this code behind a pseudo terminal (sim_serial.cpp).
set -e
cd "$(dirname "$0")"
out=$(mktemp -d)
trap 'kill $sim 2>/dev/null || true; rm -rf "$out"' EXIT
cxx="${1:-g++} -std=c++23 -O1 -Wall -Wextra -Werror"
$cxx -o "$out/test_bootloader" test_bootloader.cpp
"$out/test_bootloader"

$cxx -o "$out/sim_serial" sim_serial.cpp
head -c 50021 /dev/urandom > "$out/image.bin"
sim=
for mode in bootloader application console; do
    "$out/sim_serial" "$out/flash.bin" $mode > "$out/terminal" &
    sim=$!
    for try in 1 2 3 4 5 6 7 8 9 10; do
        [ -s "$out/terminal" ] && break
        sleep 0.1
    done
    python3 ../../../scripts/load_can.py --serial "$(cat "$out/terminal")" --address 0x8004000 --file "$out/image.bin" > "$out/log" 2>&1 || {
        cat "$out/log"
        echo "load_can.py --serial failed (node in its $mode)"
        exit 1
    }
    kill $sim
    wait $sim 2>/dev/null || true
    sim=
    after="node is 'application' after the reset"
    [ $mode = console ] && after="node does not answer after the reset (an application with its console"
    grep -q "crc 0x[0-9a-f]* ok" "$out/log" && grep -qF "$after" "$out/log" &&
        head -c 50021 "$out/flash.bin" | cmp -s - "$out/image.bin" || {
        cat "$out/log"
        echo "load_can.py --serial: the flash is not the file (node in its $mode)"
        exit 1
    }
    rm -f "$out/flash.bin" "$out/terminal"
done
echo "load_can.py --serial: loaded and compared, from the bootloader, an application and a console"
