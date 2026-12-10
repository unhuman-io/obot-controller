# The radio firmware of the power board and of the e-stop remote, on ST's STM32CubeWBA package:
# see ../README.md. Included from obot3/CMakeLists.txt when STM32CUBE_WBA points at the package
# (fetch_stm32cubewba.sh gets it).
#
# Two processors: the STM32WBA54 of the boards as built (rev B), and the STM32WBA5MMG module
# (an STM32WBA55 with its crystals and antenna) of the boards as first drawn and of ST's card
# B-WBA5M-WPAN. The programs:
#
#   power_radio, power_remote                  the boards with the STM32WBA54
#   power_radio_module, power_remote_module    the same boards with the module (not built)
#   power_remote_evb                           the remote's program on B-WBA5M-WPAN, with a console
#
# Which board a program is for is a class of ../radio/board.h or ../remote/board.h.
#
# Nothing of ST's is copied into this repository. Their example BLE_BeaconHCI (the Bluetooth LE
# link layer used through HCI commands, no host stack) is compiled from the package as it is,
# all but the four files that are its beacons; ours take their place (port.c, the applications).
# Two of its headers are extended, not replaced: overlay/ is first on the include path and
# each file there includes ST's with #include_next.
#
# ST's HAL is in the build because ST's example and its Bluetooth code are written on it (clocks,
# RTC, the log's UART). Our own code does not call it: pins, wake-up lines, UARTs, the display's
# SPI and the flash are the power.wba_* modules (gpio.cppm, uart.cppm, spi.cppm, flash.cppm),
# which write the registers by ST's register header, as the other obot3 firmware does with its
# device modules. So three HAL files the example's project lists are not compiled here: nothing
# uses them (EXTI, flash). The example is for ST's Nucleo board with
# the STM32WBA55; what is different for our two processors:
#
#   STM32WBA54     ST's header for it; no switching regulator (wba54.h). The start-up file is
#                  the example's own: the three processors have the same interrupts.
#   STM32WBA5MMG   ST's header for it; the start-up file of ST's project for its module card.
#
# Both get the linker script of ST's project for the module card (the three have the same
# memory; it keeps the last 16 K of the flash free), and the link layer library that can also
# listen (ST's beacon only sends).
set(WBA ${STM32CUBE_WBA})
set(WBA_APP ${WBA}/Projects/NUCLEO-WBA55CG/Applications/BLE/BLE_BeaconHCI)
set(WBA_MODULE ${WBA}/Projects/B-WBA5M-WPAN/Applications/BLE/BLE_HR_P2PServer/STM32CubeIDE)
set(WBA_WPAN ${WBA}/Middlewares/ST/STM32_WPAN)
get_filename_component(POWER_DIR ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)   # no ".." left in it: cmake 3.28 needs that for module files

set(POWER_WBA_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/port.c
    ${WBA_APP}/STM32CubeIDE/Application/User/Core/syscalls.c
    ${WBA_APP}/STM32CubeIDE/Application/User/Core/sysmem.c
    ${WBA_APP}/Core/Src/app_entry.c
    ${WBA_APP}/Core/Src/main.c
    ${WBA_APP}/Core/Src/stm32wbaxx_hal_msp.c
    ${WBA_APP}/Core/Src/stm32wbaxx_it.c
    ${WBA_APP}/Core/Src/system_stm32wbaxx.c
    ${WBA_APP}/STM32_WPAN/App/app_ble.c
    ${WBA_APP}/STM32_WPAN/Target/bleplat.c
    ${WBA_APP}/STM32_WPAN/Target/host_stack_if.c
    ${WBA_APP}/STM32_WPAN/Target/linklayer_plat.c
    ${WBA_APP}/STM32_WPAN/Target/ll_sys_if.c
    ${WBA_APP}/STM32_WPAN/Target/power_table.c
    ${WBA_APP}/System/Config/ADC_Ctrl/adc_ctrl_conf.c
    ${WBA_APP}/System/Config/Debug_GPIO/app_debug.c
    ${WBA_APP}/System/Config/LowPower/peripheral_init.c
    ${WBA_APP}/System/Config/LowPower/user_low_power_config.c
    ${WBA_APP}/System/Interfaces/stm32_lpm_if.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_adc.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_adc_ex.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_cortex.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_crc.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_crc_ex.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_cryp.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_cryp_ex.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_dma.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_dma_ex.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_gpio.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_pwr.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_pwr_ex.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_ramcfg.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_rcc.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_rcc_ex.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_rng.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_rng_ex.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_rtc.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_rtc_ex.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_uart.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_hal_uart_ex.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_ll_adc.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_ll_exti.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_ll_gpio.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_ll_icache.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_ll_pka.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_ll_tim.c
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Src/stm32wbaxx_ll_utils.c
    ${WBA}/Middlewares/ST/STM32_WPAN/ble/svc/Src/svc_ctl.c
    ${WBA}/Middlewares/ST/STM32_WPAN/link_layer/ll_sys/src/ll_sys_cs.c
    ${WBA}/Middlewares/ST/STM32_WPAN/link_layer/ll_sys/src/ll_sys_dp_slp.c
    ${WBA}/Middlewares/ST/STM32_WPAN/link_layer/ll_sys/src/ll_sys_intf.c
    ${WBA}/Middlewares/ST/STM32_WPAN/link_layer/ll_sys/src/ll_sys_startup.c
    ${WBA}/Projects/Common/WPAN/Interfaces/adv_trace_usart_if.c
    ${WBA}/Projects/Common/WPAN/Interfaces/hw_aes.c
    ${WBA}/Projects/Common/WPAN/Interfaces/hw_otp.c
    ${WBA}/Projects/Common/WPAN/Interfaces/hw_rng.c
    ${WBA}/Projects/Common/WPAN/Interfaces/timer_if.c
    ${WBA}/Projects/Common/WPAN/Modules/BasicAES/baes_ccm.c
    ${WBA}/Projects/Common/WPAN/Modules/BasicAES/baes_cmac.c
    ${WBA}/Projects/Common/WPAN/Modules/BasicAES/baes_ecb.c
    ${WBA}/Projects/Common/WPAN/Modules/Log/log_module.c
    ${WBA}/Projects/Common/WPAN/Modules/MemoryManager/advanced_memory_manager.c
    ${WBA}/Projects/Common/WPAN/Modules/MemoryManager/stm32_mm.c
    ${WBA}/Projects/Common/WPAN/Modules/RTDebug/RTDebug.c
    ${WBA}/Projects/Common/WPAN/Modules/RTDebug/RTDebug_dtb.c
    ${WBA}/Projects/Common/WPAN/Modules/SerialCmdInterpreter/serial_cmd_interpreter.c
    ${WBA}/Projects/Common/WPAN/Modules/adc_ctrl.c
    ${WBA}/Projects/Common/WPAN/Modules/app_sys.c
    ${WBA}/Projects/Common/WPAN/Modules/otp.c
    ${WBA}/Projects/Common/WPAN/Modules/pka_ctrl.c
    ${WBA}/Projects/Common/WPAN/Modules/scm.c
    ${WBA}/Projects/Common/WPAN/Modules/stm_list.c
    ${WBA}/Projects/Common/WPAN/Modules/stm_queue.c
    ${WBA}/Projects/Common/WPAN/Modules/temp_measurement.c
    ${WBA}/Projects/Common/WPAN/Modules/wpan_utils.c
    ${WBA}/Projects/Common/WPAN/Startup/stm32wbaxx_ResetHandler_GCC.s
    ${WBA}/Utilities/lpm/tiny_lpm/stm32_lpm.c
    ${WBA}/Utilities/misc/stm32_mem.c
    ${WBA}/Utilities/misc/stm32_systime.c
    ${WBA}/Utilities/misc/stm32_tiny_sscanf.c
    ${WBA}/Utilities/misc/stm32_tiny_vsnprintf.c
    ${WBA}/Utilities/sequencer/stm32_seq.c
    ${WBA}/Utilities/tim_serv/stm32_timer.c
    ${WBA}/Utilities/trace/adv_trace/stm32_adv_trace.c)
set(POWER_WBA_INCLUDES
    ${CMAKE_CURRENT_LIST_DIR}/overlay       # first: app_conf.h and ble_conf.h, each on top of ST's
    ${CMAKE_CURRENT_LIST_DIR}
    ${WBA_APP}/Core/Inc
    ${WBA_APP}/STM32_WPAN/App
    ${WBA_APP}/STM32_WPAN/Target
    ${WBA_APP}/System/Config
    ${WBA_APP}/System/Config/ADC_Ctrl
    ${WBA_APP}/System/Config/Debug_GPIO
    ${WBA_APP}/System/Config/Log
    ${WBA_APP}/System/Config/LowPower
    ${WBA_APP}/System/Interfaces
    ${WBA}/Drivers/CMSIS/Device/ST/STM32WBAxx/Include
    ${WBA}/Drivers/CMSIS/Include
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Inc
    ${WBA}/Drivers/STM32WBAxx_HAL_Driver/Inc/Legacy
    ${WBA_WPAN}
    ${WBA_WPAN}/ble/stack/include
    ${WBA_WPAN}/ble/stack/include/auto
    ${WBA_WPAN}/ble/svc/Inc
    ${WBA_WPAN}/ble/svc/Src
    ${WBA_WPAN}/link_layer/ll_cmd_lib/config/ble_basic
    ${WBA_WPAN}/link_layer/ll_cmd_lib/inc
    ${WBA_WPAN}/link_layer/ll_cmd_lib/inc/_40nm_reg_files
    ${WBA_WPAN}/link_layer/ll_cmd_lib/inc/ot_inc
    ${WBA_WPAN}/link_layer/ll_sys/inc
    ${WBA}/Projects/Common/WPAN/Interfaces
    ${WBA}/Projects/Common/WPAN/Modules
    ${WBA}/Projects/Common/WPAN/Modules/BasicAES
    ${WBA}/Projects/Common/WPAN/Modules/Log
    ${WBA}/Projects/Common/WPAN/Modules/MemoryManager
    ${WBA}/Projects/Common/WPAN/Modules/RTDebug
    ${WBA}/Projects/Common/WPAN/Modules/SerialCmdInterpreter
    ${WBA}/Utilities/lpm/tiny_lpm
    ${WBA}/Utilities/misc
    ${WBA}/Utilities/sequencer
    ${WBA}/Utilities/tim_serv
    ${WBA}/Utilities/trace/adv_trace)

# power_wba_platform(<library> <STM32WBA54xx | STM32WBA5Mxx> [definitions...]): ST's code and port.c (what
# has to go through it: radio, timers, sleep, the shared ADC, the log) for one processor. POWER_WBA_CONSOLE among the definitions: with ST's log on USART1, for port.h's console.
function(power_wba_platform name device)
    if(device STREQUAL STM32WBA54xx)
        set(startup ${WBA_APP}/STM32CubeIDE/Application/User/Startup/startup_stm32wba55cgux.s)
    else()
        set(startup ${WBA_MODULE}/Application/User/Startup/startup_stm32wba5mjghx.s)
    endif()
    add_library(${name} OBJECT ${startup} ${POWER_WBA_SOURCES})
    target_link_libraries(${name} PUBLIC arch_cortex_m33f)
    target_compile_definitions(${name} PUBLIC USE_HAL_DRIVER USE_FULL_LL_DRIVER ${device} BLE_LL ${ARGN})
    target_include_directories(${name} PUBLIC ${POWER_WBA_INCLUDES})
    # ST's libraries are built with gcc's enums (as small as their values allow); clang has to be told.
    # No link time optimisation across code that is not ours.
    target_compile_options(${name} PUBLIC -fno-lto $<$<OR:$<C_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:Clang>>:-fshort-enums>)
    target_compile_options(${name} PRIVATE -w)    # ST's code is not written for -Werror
    if(device STREQUAL STM32WBA54xx)
        target_compile_options(${name} PRIVATE $<$<COMPILE_LANGUAGE:C>:-include> $<$<COMPILE_LANGUAGE:C>:${POWER_DIR}/wba/wba54.h>)
    endif()
    set_target_properties(${name} PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
endfunction()
power_wba_platform(power_wba54 STM32WBA54xx)
power_wba_platform(power_wba5mmg STM32WBA5Mxx)
power_wba_platform(power_wba5mmg_console STM32WBA5Mxx POWER_WBA_CONSOLE)

# (ST's sysmem.c gets NULL and ptrdiff_t through gcc's errno.h; other C libraries' do not bring them)
set_source_files_properties(${WBA_APP}/STM32CubeIDE/Application/User/Core/sysmem.c PROPERTIES COMPILE_OPTIONS "-include;stddef.h")

# ST's linker script for the module card is written for GNU ld; lld stops at two things in it. It
# uses its RAM region a few lines before it defines it: the build's copy has that line moved to
# the end. And it marks sections (READONLY), which only says what a section in the flash is
# anyway: left out. Its last 16 K of flash are kept free of code ("NVM"); the pairing record
# (port.c) is in the last page.
file(READ ${WBA_MODULE}/STM32WBA5MMGHX_FLASH.ld power_wba_ld)
string(REPLACE "_estack = ORIGIN(RAM) + LENGTH(RAM);" "" power_wba_ld "${power_wba_ld}")
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    string(REPLACE "(READONLY)" "" power_wba_ld "${power_wba_ld}")
endif()
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/power_wba.ld "${power_wba_ld}\n_estack = ORIGIN(RAM) + LENGTH(RAM);\n")

# add_power_wba_target(<name> <platform library> <application source> [definitions...])
function(add_power_wba_target name platform source)
    set(tgt ${name}.elf)
    add_executable(${tgt} ${source})
    target_compile_definitions(${tgt} PRIVATE ${ARGN})
    # (the two libraries call each other: GNU ld has to be told to look again)
    target_link_libraries(${tgt} PRIVATE ${platform} -Wl,--start-group
        ${WBA_WPAN}/link_layer/ll_cmd_lib/lib/LinkLayer_BLE_Basic_V3_0.a
        ${WBA_WPAN}/ble/stack/lib/stm32wba_ble_stack_llo.a -Wl,--end-group)
    target_sources(${tgt} PRIVATE FILE_SET CXX_MODULES BASE_DIRS ${POWER_DIR} FILES
        ${POWER_DIR}/common/frame.cppm ${POWER_DIR}/common/font.cppm ${POWER_DIR}/common/screen.cppm ${POWER_DIR}/common/aes.cppm
        ${POWER_DIR}/common/messages.cppm ${POWER_DIR}/common/logic.cppm ${POWER_DIR}/common/dock.cppm ${POWER_DIR}/common/console.cppm
        ${POWER_DIR}/common/queue.cppm ${POWER_DIR}/common/store.cppm
        ${POWER_DIR}/wba/gpio.cppm ${POWER_DIR}/wba/uart.cppm ${POWER_DIR}/wba/spi.cppm ${POWER_DIR}/wba/flash.cppm)
    target_compile_options(${tgt} PRIVATE -fno-use-cxa-atexit -fno-threadsafe-statics -fno-exceptions -fno-rtti -fno-unwind-tables)
    set_target_properties(${tgt} PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
    target_link_options(${tgt} PRIVATE -fno-lto -T${CMAKE_CURRENT_BINARY_DIR}/power_wba.ld
        $<$<CXX_COMPILER_ID:GNU>:-Wl,--no-warn-rwx-segments>
        "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/${name}.map")
    # The image for the flash. Without two sections that are only room in the RAM (the link layer's
    # buffer, which ST's library puts in a section of its own, and the heap and stack): lld gives
    # them contents and no place in the flash, and the image would reach from the flash to the RAM,
    # 400 MB of nothing.
    add_custom_command(TARGET ${tgt} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary -R TAG_HostStack -R ._user_heap_stack $<TARGET_FILE:${tgt}> ${CMAKE_CURRENT_BINARY_DIR}/${name}.bin)
endfunction()

# the boards as built, with the STM32WBA54
add_power_wba_target(power_radio power_wba54 ${POWER_DIR}/radio/radio_app.cpp POWER_RADIO_BOARD=ControllerWba54)
add_power_wba_target(power_remote power_wba54 ${POWER_DIR}/remote/remote_app.cpp POWER_REMOTE_BOARD=RemoteWba54)
# the same boards with the STM32WBA5MMG module
add_power_wba_target(power_radio_module power_wba5mmg ${POWER_DIR}/radio/radio_app.cpp POWER_RADIO_BOARD=ControllerModule)
add_power_wba_target(power_remote_module power_wba5mmg ${POWER_DIR}/remote/remote_app.cpp POWER_REMOTE_BOARD=RemoteModule)
# the remote's program on ST's B-WBA5M-WPAN, for the bench
add_power_wba_target(power_remote_evb power_wba5mmg_console ${POWER_DIR}/remote/remote_app.cpp POWER_REMOTE_BOARD=RemoteEvb)
