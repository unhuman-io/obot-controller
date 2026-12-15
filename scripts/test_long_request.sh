#!/bin/bash
# A text api request of more than a packet, which motor_util sends in several
# and the firmware joins, on the node that motor_util's arguments give:
#
#   test_long_request.sh -p 1-3.1
#   test_long_request.sh -u -p 1-3.1
#   test_long_request.sh -f can0:1
#
# Nothing is set. A request is api_name=<index> with zeros before the index, so
# its last bytes pick the answer, which is that of the short request. Needs a
# motor_util that sends long requests: motor-realtime's develop.
if [ $# -lt 1 ]; then
    sed -n '2,11p' "$0"
    exit 2
fi
ask() { motor_util "${node[@]}" --no-list --set-api "$1" | tail -n1; }
node=("$@")

count=$(ask api_length)
if ! [ "$count" -gt 0 ] 2>/dev/null; then
    echo "no api_length from ${node[*]}: '$count'"
    exit 1
fi
status=0
for length in 64 65 120 121 500 1000; do
    index=$(( length * 7 % count ))
    short=$(ask api_name=$index)
    long=$(ask api_name=$(printf '%0*d' $(( length - 9 - ${#index} )) 0)$index)
    if [ -n "$short" ] && [ "$long" == "$short" ]; then
        echo "request of $length bytes: $long"
    else
        echo "request of $length bytes: '$long', expected '$short'"
        status=1
    fi
done
# more than the firmware joins
refused=$(ask $(printf 'y%.0s' $(seq 1001)))
if [ "$refused" == "long request error" ]; then
    echo "request of 1001 bytes: $refused"
else
    echo "request of 1001 bytes: '$refused', expected 'long request error'"
    status=1
fi
exit $status
