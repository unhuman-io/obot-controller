# cmake -DBOOT=<file> -DAPP=<file> -DTO=<file> -P join.cmake
# One image for a blank processor, to go at 0x08000000: the bootloader, 0xFF up to 16 K (where the
# program is linked to start), the program.
set(room 16384)
file(SIZE ${BOOT} size)
if(size GREATER room)
    message(FATAL_ERROR "${BOOT} is ${size} bytes: more than the ${room} the bootloader has")
endif()
math(EXPR fill "${room} - ${size}")
execute_process(COMMAND sh -c "{ cat '${BOOT}' && head -c ${fill} /dev/zero | tr '\\000' '\\377' && cat '${APP}'; } > '${TO}'" RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "could not write ${TO}")
endif()
