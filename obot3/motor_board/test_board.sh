#!/bin/bash
# A motor_board firmware on a board of the test rack, see test_motor_board.py
#
#   test_board.sh <kind> <usb path> <.bin> <load script of other firmware>
#   test_board.sh motor 1-3.1 obot3_motor_enc.bin motor_enc/load_motor_enc.sh
#
# The board is left with the other firmware, however this ends.
if [ $# -ne 4 ]; then
    sed -n '2,7p' "$0"
    exit 2
fi
kind=$1
path=$2
bin=$(realpath "$3")
other=$(realpath "$4")
here=$(dirname "$(realpath "$0")")
tmp=$(mktemp -d)
status=1
finish() {
    echo "--- back to $(basename "$other")"
    "$other" -p "$path" > "$tmp/other" 2>&1 || { cat "$tmp/other"; status=1; }
    sleep 6
    rm -rf "$tmp"
    exit $status
}
trap finish EXIT

version=$(basename "$bin" .bin)
echo "--- load $version"
dfu-util -a0 -s 0x8000000 -D "$bin" -p "$path" > "$tmp/load" 2>&1 || { cat "$tmp/load"; exit 1; }
dfu-util -a0 -s 0x8000000:8:leave -U "$tmp/leave" -p "$path" >> "$tmp/load" 2>&1
for _ in $(seq 20); do
    sleep 0.5
    motor_util -p "$path" --list-names-only > "$tmp/name" 2> /dev/null && grep -q "^\(obot3_motor_enc\|obot3_motor_9\|wr\|wl\)$" "$tmp/name" && break
done
if ! grep -q "^\(obot3_motor_enc\|obot3_motor_9\|wr\|wl\)$" "$tmp/name"; then
    cat "$tmp/load" "$tmp/name"
    dfu-util -l
    echo "FAILED: the board does not run the firmware"
    exit 1
fi
motor_util -p "$path" -l
python3 "$here/test_motor_board.py" "$kind" "$path" && status=0
