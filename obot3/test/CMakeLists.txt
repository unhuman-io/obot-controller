# The obot3 code that does not need the board, built for the host: its unit
# tests, with the sanitizers, a coverage report, the fuzz tests and the compile
# commands that clang-tidy reads. See README.md here.
#
#   cmake --preset sanitize -S obot3/test && cmake --build --preset sanitize && ctest --preset sanitize
#
# The run.sh scripts next to the tests build the same tests with one compiler
# call each, without cmake.
cmake_minimum_required(VERSION 3.28)
project(obot3_host_tests CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_COLOR_DIAGNOSTICS ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
# The tests check with their own CHECK, and the code's asserts stay on as well
foreach(type RELWITHDEBINFO RELEASE MINSIZEREL)
    string(REPLACE "-DNDEBUG" "" CMAKE_CXX_FLAGS_${type} "${CMAKE_CXX_FLAGS_${type}}")
endforeach()

set(OBOT3_SANITIZE "" CACHE STRING "Sanitizers for the tests, as -fsanitize takes them: address,undefined")
option(OBOT3_COVERAGE "Count the lines that the tests run (gcc: gcovr, clang: llvm-cov)" OFF)
option(OBOT3_FIRMWARE_MATH "The floating point options of the firmware: -ffast-math and single precision constants" OFF)
option(OBOT3_FUZZ "Build the fuzz tests (clang, libFuzzer)" OFF)
option(OBOT3_WERROR "Warnings are errors" ON)

get_filename_component(obot3 ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)
include_directories(${obot3})

# designated initializers leave fields out on purpose all over this code
add_compile_options(-Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
if(OBOT3_WERROR)
    add_compile_options(-Werror)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_compile_options(-Wno-c99-designator)
endif()

if(OBOT3_SANITIZE)
    # No recovery: the first report ends the test, with a stack trace
    add_compile_options(-fsanitize=${OBOT3_SANITIZE} -fno-sanitize-recover=all -fno-omit-frame-pointer)
    add_link_options(-fsanitize=${OBOT3_SANITIZE})
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND OBOT3_SANITIZE MATCHES "undefined")
        # Not undefined, but not meant anywhere in this code either: a float that
        # is divided by zero, and an index beyond an array of a known size
        add_compile_options(-fsanitize=float-divide-by-zero,local-bounds)
        add_link_options(-fsanitize=float-divide-by-zero,local-bounds)
    endif()
endif()
if(OBOT3_FUZZ)
    # the fuzzer watches which branches an input takes, in the modules too
    add_compile_options(-fsanitize=fuzzer-no-link)
    add_link_options(-fsanitize=fuzzer-no-link)
endif()
if(OBOT3_COVERAGE)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        add_compile_options(-fprofile-instr-generate -fcoverage-mapping)
        add_link_options(-fprofile-instr-generate)
    else()
        add_compile_options(--coverage -fprofile-abs-path)
        add_link_options(--coverage)
    endif()
    add_compile_options(-O0)
endif()
if(OBOT3_FIRMWARE_MATH)
    # as the top CMakeLists.txt has them
    add_compile_options(-ffast-math -fno-finite-math-only)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        add_compile_options(-Xclang -cl-single-precision-constant)
    else()
        add_compile_options(-fsingle-precision-constant)
    endif()
endif()

# The modules, as the firmware has them
function(obot3_modules name)
    add_library(${name} STATIC)
    target_sources(${name} PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${obot3} FILES ${ARGN})
    target_compile_options(${name} PRIVATE -Wdouble-promotion)     # as the firmware: a double is a library call there
endfunction()
obot3_modules(obot3_control
    ${obot3}/control/latest.cppm ${obot3}/control/control_fun.cppm ${obot3}/control/sincos.cppm ${obot3}/control/foc.cppm
    ${obot3}/control/motor_controller.cppm ${obot3}/control/clock.cppm ${obot3}/control/supervisor.cppm
    ${obot3}/control/winding.cppm ${obot3}/control/zero_check.cppm)
obot3_modules(obot3_usb ${obot3}/usb/usb_control.cppm ${obot3}/usb/usb_device.cppm ${obot3}/usb/usb_dfu.cppm)
obot3_modules(obot3_calibration ${obot3}/calibration/calibration.cppm)
obot3_modules(obot3_encoder ${obot3}/encoder/ichaus.cppm)

enable_testing()
# obot3_test(<name> <source> <libraries...>)
function(obot3_test name source)
    add_executable(${name} ${obot3}/${source})
    target_link_libraries(${name} PRIVATE ${ARGN})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 300
        ENVIRONMENT "UBSAN_OPTIONS=print_stacktrace=1;ASAN_OPTIONS=detect_stack_use_after_return=1:strict_string_checks=1;LLVM_PROFILE_FILE=${CMAKE_BINARY_DIR}/profiles/${name}.profraw")
endfunction()
obot3_test(test_control control/test/test_control.cpp obot3_control)
obot3_test(test_clock control/test/test_clock.cpp obot3_control)
obot3_test(test_supervisor control/test/test_supervisor.cpp obot3_control)
obot3_test(test_winding control/test/test_winding.cpp obot3_control)
obot3_test(test_zero_check control/test/test_zero_check.cpp obot3_control)
obot3_test(test_recorder control/test/test_recorder.cpp)
target_include_directories(test_recorder PRIVATE ${obot3}/control)
obot3_test(test_calibration calibration/test/test_calibration.cpp obot3_calibration)
obot3_test(test_ichaus encoder/test/test_ichaus.cpp obot3_encoder)
obot3_test(test_usb usb/test/test_usb.cpp obot3_usb)
obot3_test(test_dfu usb/test/test_dfu.cpp obot3_usb)
obot3_test(test_text_api test/test_text_api.cpp obot3_calibration)
obot3_test(test_loops test/test_loops.cpp obot3_control)
obot3_test(test_cycle_stats test/test_cycle_stats.cpp)
# the firmware's own handlers, so without the sanitizers, whose runtime has handlers of the same names
obot3_test(test_ubsan_runtime test/test_ubsan_runtime.cpp)
target_sources(test_ubsan_runtime PRIVATE ${obot3}/ubsan/ubsan_handlers.cpp)
target_compile_definitions(test_ubsan_runtime PRIVATE OBOT3_UBSAN=1)
target_compile_options(test_ubsan_runtime PRIVATE -fno-sanitize=all)
target_link_options(test_ubsan_runtime PRIVATE -fno-sanitize=all)

if(OBOT3_FUZZ)
    add_subdirectory(fuzz)
endif()
