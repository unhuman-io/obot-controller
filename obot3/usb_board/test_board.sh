#!/bin/bash
# obot3_usb_board on a motor board, over USB: what motor_util finds, the text
# api, the device's answers to all kinds of requests, and the calibration,
# which has to last through a load of this and of other firmware.
#
#   test_board.sh <usb path> <obot3_usb_board.bin> <load script of other firmware>
#   test_board.sh 1-3.7 obot3_usb_board.bin motor_aksim_20_19/load_motor_aksim_20_19.sh
#
# The motor stays off. The board is left with the other firmware, however this ends.
if [ $# -ne 3 ]; then
    sed -n '2,11p' "$0"
    exit 2
fi
path=$1
bin=$(realpath "$2")
other=$(realpath "$3")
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
fail() {
    echo "FAILED: $*"
    exit 1
}
ask() { motor_util -p "$path" --no-list --set-api "$1" | tail -n1 | sed 's/^[^ ]*: //'; }
expect() { # request, answer
    local answer
    answer=$(ask "$1")
    [ "$answer" == "$2" ] || fail "$1: '$answer', expected '$2'"
    echo "$1: $answer"
}
load() {
    dfu-util -a0 -s 0x8000000 -D "$bin" -p "$path" > "$tmp/load" 2>&1 || { cat "$tmp/load"; fail "load"; }
    rm -f "$tmp/leave"
    dfu-util -a0 -s 0x8000000:8:leave -U "$tmp/leave" -p "$path" >> "$tmp/load" 2>&1
    for _ in $(seq 20); do
        sleep 0.5
        [ "$(motor_util -p "$path" --list-names-only 2> /dev/null)" == usb_board ] && return
    done
    cat "$tmp/load"
    dfu-util -l
    fail "no usb_board on $path after the load"
}

echo "--- load"
load
motor_util -p "$path" -l
[ "$(cat "/sys/bus/usb/devices/$path/serial")" == "$(ask serial)" ] || fail "serial number"

echo "--- text api"
expect name usb_board
"$here/../../scripts/test_long_request.sh" -p "$path" || fail "long requests, kernel driver"
"$here/../../scripts/test_long_request.sh" -u -p "$path" || fail "long requests, user space"

echo "--- usb device"
failures=0
python3 "$here/test_usb_device.py" "$path" || failures=1    # the rest can still be tested

echo "--- calibration"
expect cal_erase ok
expect cal_valid 0
expect cal_load "no calibration"
ask cal_electrical_zero=-123456 > /dev/null
ask cal_ib_gain=0.975 > /dev/null
ask cal_encoder_dir=-1 > /dev/null
expect cal_valid 25
expect cal_save ok
expect cal_sequence 1
ask cal_electrical_zero=5 > /dev/null
expect cal_load ok
check() { # sequence
    expect cal_electrical_zero -123456
    expect cal_ib_gain 0.975
    expect cal_encoder_dir -1
    expect cal_valid 25
    expect cal_sequence "$1"
}
check 1
expect cal_save ok
expect cal_sequence 1 # nothing new: not written
echo "--- calibration after a load of this firmware"
load
check 1
ask cal_electrical_zero=-123457 > /dev/null
expect cal_save ok
ask cal_electrical_zero=-123456 > /dev/null
expect cal_save ok
echo "--- calibration after a load of $(basename "$other")"
"$other" -p "$path" > "$tmp/other" 2>&1 || { cat "$tmp/other"; fail "load of the other firmware"; }
sleep 6
load
check 3

echo "--- reset"
ask reset > /dev/null
sleep 3
check 3
expect cal_erase ok
[ $failures -eq 0 ] || fail "usb device"
echo "usb board: ok"
status=0
