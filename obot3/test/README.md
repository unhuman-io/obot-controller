# Tests of the obot3 code

What checks the obot3 firmware, where it runs, and how to run it by hand. CI
runs all of it on every push, see `.github/workflows/arm_build.yml`.

| What | Where | Command |
| --- | --- | --- |
| Unit tests | host | `obot3/test/run.sh gcc` |
| Unit tests with the firmware's floating point options | host | `obot3/test/run.sh firmware-math` |
| Unit tests with the address and undefined behavior sanitizers | host, clang | `obot3/test/run.sh` |
| Fuzz tests, with the same sanitizers | host, clang | `obot3/test/fuzz/run.sh [seconds]` |
| clang-tidy | host, clang | `obot3/test/tidy.sh` |
| Lines that the unit tests run | host, clang | `obot3/test/coverage.sh [directory]` |
| System test | test rack | `obot3/motor_board/test_board.sh` |
| System test with the undefined behavior sanitizer in the firmware | test rack, llvm build | `obot3/motor_board/test_board.sh ... --ubsan` |

The host needs cmake 3.28, ninja, g++ 14 and, for all but the first two, clang
with its tools (Ubuntu: `g++-14 clang clang-tools clang-tidy llvm
libclang-rt-dev ninja-build`). Everything is built in `build/host-<preset>`.

## Unit tests

`CMakeLists.txt` here builds the modules of `control`, `usb`, `encoder` and
`calibration` once and each test as a program for ctest. The tests are the
ones next to the code (`obot3/control/test` and so on, which their own
`run.sh` scripts build too) and the ones in this directory, for the code that
is not in a module:

- `test_text_api.cpp`: numbers to and from text, variables, the gdb packets, the calibration requests
- `test_loops.cpp`: what the loops hand each other (`loops.h`, `system.h`, `basic_config.h`)
- `test_cycle_stats.cpp`
- `test_ubsan_runtime.cpp`: the list of the on board sanitizer, below

A test is added with one `obot3_test(...)` line in `CMakeLists.txt`.

The presets, in `CMakePresets.json`: `gcc`, `firmware-math` (`-ffast-math
-fno-finite-math-only -fsingle-precision-constant`, as the firmware has them),
`sanitize`, `coverage`, `fuzz` and `tidy`. `run.sh <preset> [cmake options]`
configures, builds and runs one, for example `run.sh gcc
-DCMAKE_CXX_COMPILER=g++-14`.

## Fuzz tests

`fuzz/` has a libFuzzer program for each part that takes bytes from outside,
built with the address and undefined behavior sanitizers:

| Program | Input | Has to hold |
| --- | --- | --- |
| `fuzz_text` | text api requests and gdb packets | answers end and fit, a number that is taken is finite |
| `fuzz_usb` | setup packets and data of the USB device | no packet longer than its endpoint takes, none onto one that is still there |
| `fuzz_dfu` | requests to the bootloader | nothing is erased or written outside of the application's flash |
| `fuzz_calibration` | flash contents, then saves that are cut short | writes stay in the two pages and on erased flash; after a cut the old or the new record is there |
| `fuzz_encoder` | iC-Haus frames, recorder and excitation settings | a bad frame moves nothing, the recorder stays within its memory |
| `fuzz_control` | host commands through supervisor, controllers and FOC | every output is a number within its limits |

`fuzz/run.sh 60` runs each for a minute. What one finds is left as
`build/host-fuzz/fuzz/crash-*`, and `build/host-fuzz/fuzz/fuzz_text crash-...`
runs that input again. `REQUIRE` of `fuzz/fuzz.h` is the check to use in one.

## clang-tidy

The checks are in `obot3/.clang-tidy`, with the reason for each one that is
off. A warning is an error. `tidy.sh` builds the `tidy` preset for the compile
commands and the modules, and needs the clang-tidy of the clang that built
them. A line that is right as it is gets `// NOLINT(check-name)` and a word on
why.

## Undefined behavior sanitizer on the board

`obot3_motor_enc_ubsan` and `obot3_motor_9_ubsan` are the test rack's firmware
built with `-fsanitize=undefined` (llvm preset only: gcc 15 stops with an
internal error on a module with the sanitizer). The checks call the handlers
of `obot3/ubsan/ubsan_handlers.cpp`, which note the place and the kind and let
the firmware go on. Text api:

    ubsan         2 hits at 1 places
                  ubsan.h:137:15 shift out of bounds x2
    ubsan=0       forgets them
    ubsan_test    does one on purpose, to see that the checks are there

A firmware without the sanitizer answers `off`. The build is about a quarter
larger and its loops take longer, so it is for the rack and not for a robot.
The system test with `--ubsan` asks after every part of it and fails on any
hit.

    cmake --preset llvm && cmake --build --preset llvm -t obot3_motor_enc_ubsan.elf
    obot3/motor_board/test_board.sh motor 1-3.1 build/llvm/obot3/obot3_motor_enc_ubsan motor_enc/load_motor_enc.sh --ubsan

## System test

`obot3/motor_board/test_motor_board.py`, started by `test_board.sh` on the
rack's motor (`motor`) and on its iC-PZ board (`encoder`): starts and resets,
the bootloader, timing, every text api request and variable, the gdb packets,
calibration with its flash pages, the recorder, and every command mode with
the motor running, with commands that are not numbers in between.
