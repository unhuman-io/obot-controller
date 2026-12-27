#!/bin/bash -e
# Builds the fuzz tests and runs each of them for a while. What one finds ends
# it: the input is left in build/host-fuzz/fuzz as crash-*, and
#   build/host-fuzz/fuzz/<test> crash-...
# runs that one input again.
#   run.sh [seconds for each, default 60] [test...]
# The inputs that a run comes up with are kept in build/host-fuzz/fuzz/corpus
# for the next one.
here=$(cd "$(dirname "$0")" && pwd)
build=$here/../../../build/host-fuzz
seconds=${1:-60}
shift || true
cmake --preset fuzz -S "$here/.." > /dev/null
cmake --build "$build" > /dev/null
cd "$build/fuzz"
tests=("$@")
[ ${#tests[@]} -ne 0 ] || tests=(fuzz_text fuzz_usb fuzz_dfu fuzz_calibration fuzz_encoder fuzz_control)
failed=0
for test in "${tests[@]}"; do
    mkdir -p "corpus/$test"
    if "./$test" -max_total_time="$seconds" -max_len=4096 -timeout=10 -print_final_stats=1 "corpus/$test" > "$test.log" 2>&1; then
        echo "$test: $(grep -o 'Done [0-9]* runs' "$test.log"), $(find "corpus/$test" -type f | wc -l) inputs kept"
    else
        failed=1
        echo "$test: FAILED"
        grep -vE '^#[0-9]+[[:space:]]+(NEW|REDUCE|pulse|INITED|RELOAD)|^[[:space:]]+NEW_FUNC|Uses:' "$test.log" | tail -60
    fi
done
exit $failed
