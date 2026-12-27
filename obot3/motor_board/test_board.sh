#!/bin/bash
# A motor_board firmware on a board of the test rack: loaded with the USB
# bootloader, again through that bootloader, and tested by test_motor_board.py
#
#   test_board.sh <kind> <usb path> <firmware without .bin> <load script of other firmware> [--ubsan]
#   test_board.sh motor 1-3.1 obot3_motor_enc motor_enc/load_motor_enc.sh
#   test_board.sh motor 1-3.1 obot3_motor_enc_ubsan motor_enc/load_motor_enc.sh --ubsan
#
# --ubsan: the firmware is the one with the undefined behavior sanitizer. The
# bootloader, which is the same, is not tested again.
#
# <firmware>.bin and <firmware>_full.bin are needed. The board is left with
# the other firmware and ST's bootloader, however this ends.
if [ $# -lt 4 ] || [ $# -gt 5 ] || { [ $# -eq 5 ] && [ "$5" != --ubsan ]; }; then
    sed -n '2,13p' "$0"
    exit 2
fi
option=$5
kind=$1
path=$2
image=$(realpath "$3.bin")
full=$(realpath "$3_full.bin")
other=$(realpath "$4")
name=$(basename "$image" .bin)
here=$(dirname "$(realpath "$0")")
tmp=$(mktemp -d)
status=1

fail() {
    echo "FAILED: $*"
    exit 1
}
# dfu-util on this board, with what it says only if it fails
dfu() {
    dfu-util -a0 -p "$path" "$@" > "$tmp/dfu" 2>&1
    local result=$?
    [ $result -eq 0 ] || cat "$tmp/dfu"
    return $result
}
listed() { dfu-util -l 2> /dev/null | grep "path=\"$path\"" | grep "$1"; }
wait_for() { # seconds, what dfu-util -l has to say
    for _ in $(seq $(($1 * 5))); do
        listed "$2" > /dev/null && return 0
        sleep 0.2
    done
    return 1
}
# From the firmware or its bootloader to ST's, which is 0483:df11. A board that
# does not answer gets there by itself in 10 s.
to_rom() {
    listed "0483:df11" > /dev/null && return 0
    rm -f "$tmp/rom"
    dfu-util -a0 -p "$path" -s 0x1FFF0000:8:leave -U "$tmp/rom" > "$tmp/dfu" 2>&1
    wait_for 15 "0483:df11"
}
finish() {
    echo "--- back to $(basename "$other")"
    to_rom || { cat "$tmp/dfu"; echo "FAILED: no way to ST's bootloader"; status=1; }
    "$other" -p "$path" > "$tmp/other" 2>&1 || { cat "$tmp/other"; status=1; }
    sleep 6
    rm -rf "$tmp"
    exit $status
}
trap finish EXIT
runs() {
    for _ in $(seq 20); do
        sleep 0.5
        motor_util -p "$path" --list-names-only > "$tmp/name" 2> /dev/null && grep -q "^\(obot3_motor_enc\|obot3_motor_9\|wr\|wl\)$" "$tmp/name" && return 0
    done
    cat "$tmp/name" "$tmp/dfu"
    dfu-util -l
    return 1
}
seconds() { echo "$(date +%s%N) $1" | awk '{printf "%.1f s", ($1 - $2) / 1e9}'; }
size=$(stat -c %s "$image")

echo "--- $name with its bootloader, through ST's"
# the obot_g474 firmware detaches to ST's bootloader, and an obot3 one to its own, from where it is one step more
listed "Internal Flash" > /dev/null || dfu-util -e -p "$path" > /dev/null 2>&1
wait_for 10 "Internal Flash"
to_rom || fail "the board does not go to ST's bootloader"
start=$(date +%s%N)
dfu -s 0x08000000 -D "$full" || fail "load"
echo "$(stat -c %s "$full") bytes loaded in $(seconds "$start")"
rm -f "$tmp/leave"
dfu -s 0x08000000:8:leave -U "$tmp/leave"
runs || fail "the board does not run the firmware"
motor_util -p "$path" -l

if [ "$kind" == motor ] && [ -z "$option" ]; then
    echo "--- the bootloader"
    dfu-util -e -p "$path" > /dev/null 2>&1
    wait_for 10 "DFU: .3293:0101.*Internal Flash" || { dfu-util -l; fail "no bootloader after a detach"; }
    listed "Internal Flash"
    for _ in 1 2 3; do
        start=$(date +%s%N)
        dfu -s 0x08002000 -D "$image" || fail "load through the bootloader"
        echo "$size bytes loaded in $(seconds "$start")"
    done
    start=$(date +%s%N)
    rm -f "$tmp/read"
    dfu -s "0x08002000:$size" -U "$tmp/read" || fail "read back"
    cmp "$tmp/read" "$image" || fail "what is read back is something else"
    echo "$size bytes read back in $(seconds "$start")"
    dfu -s 0x08000000 -D "$image" && fail "the bootloader let itself be overwritten"
    echo "that was refused, as it has to be"
    # in one go, as a load is done
    dfu -s 0x08002000:leave -D "$image"
    runs || fail "the firmware does not start from the bootloader"
    # a detach, the load and the start
    start=$(date +%s%N)
    dfu -s 0x08002000:leave -D "$image"
    runs || fail "the firmware does not start after a load from itself"
    echo "from firmware to firmware in $(seconds "$start")"
fi

echo "--- test"
python3 "$here/test_motor_board.py" "$kind" "$path" $option && status=0
