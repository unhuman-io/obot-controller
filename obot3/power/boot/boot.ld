/* The radio processors' bootloader (boot.cpp): the first two pages of the flash of an STM32WBA54 or
   STM32WBA5MMG. The application's flash starts behind it (wba.cmake moves ST's linker script there). */
ENTRY(Reset_Handler)

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x08000000, LENGTH = 16K
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 128K
}

_estack = ORIGIN(RAM) + LENGTH(RAM);

SECTIONS
{
    .isr_vector :
    {
        KEEP(*(.isr_vector))
    } > FLASH

    .text :
    {
        *(.text*)
        *(.rodata*)
        . = ALIGN(4);
    } > FLASH

    /* constructors of what is static: Reset_Handler calls them */
    .init_array :
    {
        __init_array_start = .;
        KEEP(*(.init_array*))
        __init_array_end = .;
    } > FLASH

    /* The first words of the RAM are the flag that an application leaves for the bootloader through
       a reset (port_enter_bootloader()): outside of both programs' variables. */
    .bootloader_flag (NOLOAD) :
    {
        _bootloader_flag = .;
        . += 16;
    } > RAM
    ASSERT(_bootloader_flag == 0x20000000, "the bootloader's flag has to stay the first word of the RAM")

    _sidata = LOADADDR(.data);
    .data :
    {
        _sdata = .;
        *(.data*)
        . = ALIGN(4);
        _edata = .;
    } > RAM AT> FLASH

    .bss (NOLOAD) :
    {
        __bss_start__ = .;
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        __bss_end__ = .;
    } > RAM

    /DISCARD/ :
    {
        *(.ARM.exidx*)
        *(.ARM.extab*)
    }
}
