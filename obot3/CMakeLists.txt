# add_obot3_target(<name> <device_lib> <config_dir> <extra sources...>)
function(add_obot3_target name device config_dir)
    set(tgt ${name}.elf)
    add_executable(${tgt} main.cpp memcpy.cpp ${ARGN})
    if(device MATCHES "_ubsan$")
        # In front of everything that calls them: the toolchain's libc has handlers of
        # these names too, which the linker would take for the first call that it sees
        set_property(TARGET ${tgt} PROPERTY SOURCES ubsan/ubsan_handlers.cpp main.cpp memcpy.cpp ${ARGN})
    endif()
    target_link_libraries(${tgt} PRIVATE ${device})
    target_include_directories(${tgt} PRIVATE . ${config_dir})
    # the control modules are built per target, with its device's flags
    target_sources(${tgt} PRIVATE FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
        control/latest.cppm control/control_fun.cppm control/sincos.cppm control/foc.cppm control/motor_controller.cppm
        control/clock.cppm)
    target_link_options(${tgt} PRIVATE
        -nostartfiles       # <-- Drops crt0.o completely
        "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/${name}.map"
    )
endfunction()

add_obot3_target(config1-1    device_stm32g474 config1/config1-1    config1/config1.cpp)
add_obot3_target(config1-g564 device_stm32g564 config1/config1-g564 config1/config1.cpp)
execute_process(
    COMMAND git describe --long --dirty --always --abbrev=7
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    OUTPUT_VARIABLE OBOT3_VERSION
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)
# The same in numbers, for the enum reply (obot_enum.h)
set(OBOT3_VERSION_DEFINITIONS OBOT3_VERSION="${OBOT3_VERSION}"
    OBOT3_VERSION_MAJOR=0 OBOT3_VERSION_MINOR=0 OBOT3_VERSION_COMMITS=0 OBOT3_VERSION_HASH=0 OBOT3_VERSION_DIRTY=0)
if(OBOT3_VERSION MATCHES "^v?([0-9]+)\\.([0-9]+)[^-]*-([0-9]+)-g([0-9a-f]+)(-dirty)?$")
    set(OBOT3_VERSION_DEFINITIONS OBOT3_VERSION="${OBOT3_VERSION}"
        OBOT3_VERSION_MAJOR=${CMAKE_MATCH_1} OBOT3_VERSION_MINOR=${CMAKE_MATCH_2} OBOT3_VERSION_COMMITS=${CMAKE_MATCH_3}
        OBOT3_VERSION_HASH=0x${CMAKE_MATCH_4} OBOT3_VERSION_DIRTY=$<IF:$<BOOL:${CMAKE_MATCH_5}>,1,0>)
endif()

# Two builds of the tmotor driver, behind the can bootloader at 0x08002000
# (scripts/load_can.py loads the .bin there):
#   obot3_tmotor_driver           the text api, its variables and gdb (debug_monitor.h)
#   obot3_tmotor_driver_release   neither: enum, command and status frames only
function(add_tmotor_driver name)
    add_obot3_target(${name} device_stm32g474 tmotor_driver tmotor_driver/tmotor_driver.cpp)
    target_sources(${name}.elf PRIVATE FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
        tmotor_driver/tmotor_driver.cppm)
    target_compile_definitions(${name}.elf PRIVATE ${OBOT3_VERSION_DEFINITIONS} ${ARGN})
    target_link_options(${name}.elf PRIVATE -Wl,--defsym=CUSTOM_BOOTLOADER=1)
    add_custom_command(TARGET ${name}.elf POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${name}.elf> ${CMAKE_CURRENT_BINARY_DIR}/${name}.bin)
endfunction()
add_tmotor_driver(obot3_tmotor_driver OBOT3_TEXT_API=1)
add_tmotor_driver(obot3_tmotor_driver_release OBOT3_TEXT_API=0)

# The can bootloader in front of it: the first 8K of the flash, see bootloader/bootloader.cpp
add_executable(obot3_bootloader.elf bootloader/bootloader.cpp)
target_link_libraries(obot3_bootloader.elf PRIVATE device_stm32g474)
target_include_directories(obot3_bootloader.elf PRIVATE . bootloader)
target_compile_definitions(obot3_bootloader.elf PRIVATE ${OBOT3_VERSION_DEFINITIONS})
target_compile_options(obot3_bootloader.elf PRIVATE -Os)
target_link_options(obot3_bootloader.elf PRIVATE -nostartfiles -Wl,--defsym=BOOTLOADER=1
    "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/obot3_bootloader.map")
add_custom_command(TARGET obot3_bootloader.elf POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:obot3_bootloader.elf> ${CMAKE_CURRENT_BINARY_DIR}/obot3_bootloader.bin)

# For a project that keeps a calibration on its board (calibration/calibration.cppm):
# the last 32K of the flash are not the application's
function(add_calibration tgt)
    target_sources(${tgt} PRIVATE FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES calibration/calibration.cppm)
    target_link_options(${tgt} PRIVATE -Wl,--defsym=CALIBRATION_SIZE=0x8000)
    target_compile_definitions(${tgt} PRIVATE CALIBRATION_SIZE=0x8000)
endfunction()

# An obot_g474 motor board on USB with its motor off, see usb_board/usb_board.cpp.
# The .bin is loaded at 0x08000000 with dfu-util.
add_obot3_target(obot3_usb_board device_stm32g474 usb_board usb_board/usb_board.cpp)
target_sources(obot3_usb_board.elf PRIVATE FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    usb/usb_control.cppm usb/usb_device.cppm)
add_calibration(obot3_usb_board.elf)
target_compile_definitions(obot3_usb_board.elf PRIVATE ${OBOT3_VERSION_DEFINITIONS})
add_custom_command(TARGET obot3_usb_board.elf POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:obot3_usb_board.elf> ${CMAKE_CURRENT_BINARY_DIR}/obot3_usb_board.bin)

# The USB bootloader of the motor boards, the first 8K of the flash: bootloader/usb_bootloader.cpp
add_executable(obot3_usb_bootloader.elf bootloader/usb_bootloader.cpp)
target_link_libraries(obot3_usb_bootloader.elf PRIVATE device_stm32g474)
target_include_directories(obot3_usb_bootloader.elf PRIVATE . bootloader)
target_sources(obot3_usb_bootloader.elf PRIVATE FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    usb/usb_control.cppm usb/usb_dfu.cppm)
target_compile_definitions(obot3_usb_bootloader.elf PRIVATE ${OBOT3_VERSION_DEFINITIONS})
target_compile_options(obot3_usb_bootloader.elf PRIVATE -Os)
target_link_options(obot3_usb_bootloader.elf PRIVATE -nostartfiles -Wl,--defsym=BOOTLOADER=1
    "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/obot3_usb_bootloader.map")
add_custom_command(TARGET obot3_usb_bootloader.elf POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:obot3_usb_bootloader.elf> ${CMAKE_CURRENT_BINARY_DIR}/obot3_usb_bootloader.bin
    # the same, filled up to where the application starts
    COMMAND ${CMAKE_OBJCOPY} -O binary --gap-fill 0xFF --pad-to 0x08002000 $<TARGET_FILE:obot3_usb_bootloader.elf> ${CMAKE_CURRENT_BINARY_DIR}/obot3_usb_bootloader_8k.bin)

# An application behind that bootloader. Two files to load:
#   <name>.bin          at 0x08002000, through the bootloader
#   <name>_full.bin     at 0x08000000, with the bootloader in front: through ST's, for a board's first time
function(add_usb_bootloader name)
    set(out ${CMAKE_CURRENT_BINARY_DIR}/${name})
    target_link_options(${name}.elf PRIVATE -Wl,--defsym=CUSTOM_BOOTLOADER=1)
    target_compile_definitions(${name}.elf PRIVATE BEHIND_BOOTLOADER=1)
    add_dependencies(${name}.elf obot3_usb_bootloader.elf)
    add_custom_command(TARGET ${name}.elf POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${name}.elf> ${out}.bin
        COMMAND ${CMAKE_COMMAND} -E cat ${CMAKE_CURRENT_BINARY_DIR}/obot3_usb_bootloader_8k.bin ${out}.bin > ${out}_full.bin)
endfunction()

# The obot_g474 motor board with a motor, on USB, see motor_board/motor_board.cpp:
#   obot3_wheel_left, obot3_wheel_right     the robot's wheels
#   obot3_motor_enc                         the motor of the test rack
#   obot3_motor_9                           the iC-PZ of the test rack
#   obot3_motor_enc_ubsan, obot3_motor_9_ubsan     the last two with the undefined behavior sanitizer
function(add_motor_board name config)
    set(device device_stm32g474)
    if(ARGN)
        set(device ${ARGN})
    endif()
    add_obot3_target(${name} ${device} motor_board/${config} motor_board/motor_board.cpp)
    target_include_directories(${name}.elf PRIVATE motor_board)
    target_sources(${name}.elf PRIVATE FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
        usb/usb_control.cppm usb/usb_device.cppm encoder/ichaus.cppm control/supervisor.cppm control/winding.cppm control/zero_check.cppm)
    add_calibration(${name}.elf)
    target_compile_definitions(${name}.elf PRIVATE ${OBOT3_VERSION_DEFINITIONS})
    add_usb_bootloader(${name})
endfunction()
add_motor_board(obot3_wheel_left wheel_left)
add_motor_board(obot3_wheel_right wheel_right)
add_motor_board(obot3_motor_enc motor_enc)
add_motor_board(obot3_motor_9 motor_9)

# The same device with -fsanitize=undefined, for everything that is linked with
# it: the device's and the drivers' modules, and the target's own sources. The
# checks that fail are noted by ubsan/ubsan_handlers.cpp and listed by the text
# api request "ubsan", see ubsan/ubsan.h. No vptr check: it needs rtti.
function(add_ubsan_device name device)
    add_library(${name} OBJECT)
    get_target_property(modules ${device} CXX_MODULE_SET)
    get_target_property(module_dirs ${device} CXX_MODULE_DIRS)
    target_sources(${name} PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${module_dirs} FILES ${modules})
    foreach(property INTERFACE_LINK_LIBRARIES INTERFACE_INCLUDE_DIRECTORIES INTERFACE_COMPILE_OPTIONS INTERFACE_LINK_OPTIONS INTERFACE_LINK_DEPENDS)
        get_target_property(value ${device} ${property})
        if(value)
            set_property(TARGET ${name} PROPERTY ${property} ${value})
        endif()
    endforeach()
    get_target_property(libraries ${device} INTERFACE_LINK_LIBRARIES)
    get_target_property(include_dirs ${device} INTERFACE_INCLUDE_DIRECTORIES)
    get_target_property(options ${device} INTERFACE_COMPILE_OPTIONS)
    target_link_libraries(${name} PRIVATE ${libraries})
    target_include_directories(${name} PRIVATE ${include_dirs})
    target_compile_options(${name} PRIVATE ${options})
    target_compile_options(${name} PUBLIC -fsanitize=undefined -fno-sanitize=vptr
        $<$<CXX_COMPILER_ID:Clang>:-fno-sanitize=function>)
    target_compile_definitions(${name} PUBLIC OBOT3_UBSAN=1)
endfunction()
# With clang only: gcc 15 stops with an internal error on a module that has the sanitizer on
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_ubsan_device(device_stm32g474_ubsan device_stm32g474)
    set_source_files_properties(ubsan/ubsan_handlers.cpp PROPERTIES COMPILE_OPTIONS -fno-sanitize=all)
    # memcpy.cpp is naked functions: the check for a missing return would put its code in front of
    # their assembler, and with it another value in r0
    set_source_files_properties(memcpy.cpp PROPERTIES COMPILE_OPTIONS -fno-sanitize=all)
    add_motor_board(obot3_motor_enc_ubsan motor_enc device_stm32g474_ubsan)
    add_motor_board(obot3_motor_9_ubsan motor_9 device_stm32g474_ubsan)
endif()
