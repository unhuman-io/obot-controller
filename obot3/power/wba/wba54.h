// Put in front of every C file of the platform when the processor is an
// STM32WBA54 (wba.cmake does it; nothing includes this).
//
// ST's example is written for the STM32WBA55 on its Nucleo board, and its
// main.c switches that chip's switching regulator on:
//     HAL_PWREx_ConfigSupply(PWR_SMPS_SUPPLY);
// The STM32WBA54 has no switching regulator, and ST's header for it has
// neither the function nor the constant, so the line would not compile. With
// this it is nothing, and the chip stays on its linear regulator: the only
// one it has.
#ifndef POWER_WBA54_H
#define POWER_WBA54_H
#define HAL_PWREx_ConfigSupply(supply) ((void)0)
#endif
