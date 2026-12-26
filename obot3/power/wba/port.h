// What the radio firmware of the power board and of the remote need from ST's
// code, as plain C functions: the radio, time and sleep, the processor's one
// ADC (which the radio measures its temperature with: ST's code shares it out)
// and, on the bench card, ST's log port as a console. port.c implements them
// on ST's Bluetooth LE link layer and utilities; the applications (../radio,
// ../remote) are C++ and see nothing of either.
//
// Everything else of the processor is not here but in C++ modules that write
// its registers, as the other obot3 firmware has them: pins and wake-up lines
// (power.wba_gpio), the UARTs (power.wba_uart), the display's SPI
// (power.wba_spi), the flash (power.wba_flash).
//
// The radio is used without connections. A node advertises a frame of up to
// 26 bytes again and again (as "manufacturer data" of a non-connectable
// advertisement) and listens for those of the one other node it is paired
// with. Who may say what is in the frames (power.messages), not in Bluetooth.
#ifndef POWER_PORT_H
#define POWER_PORT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

// ---- implemented by the application -----------------------------------------
void app_init(void);            // once, with the radio stack up
void app_tick(void);            // every port_tick_period(), and after an edge on a wake-up pin (power.wba_gpio)
// a frame from the node port_radio_listen() was given, in the radio's task
void app_radio_received(const uint8_t* frame, uint8_t length, int8_t rssi);

// ---- time, sleep -------------------------------------------------------------
uint32_t port_ms(void);                 // since start; goes on through sleep
void port_tick_period(uint32_t ms);
// false: the processor's clocks stay on between events (UART, SPI and ADC in use: some mA).
// true: Stop mode between events (tens of uA with the radio's own sleep).
void port_allow_stop(bool allow);
// A reset into the bootloader (../boot/boot.cpp), which then waits for a program. Does not return.
void port_enter_bootloader(void);
// A random number from the radio's generator. false: there is none now, and *value is 0
bool port_random(uint32_t* value);

// ---- analog: millivolts at PA1 (ADC4 channel 8), 3.0 V full scale. The pin is analog
// unless the board's table says otherwise. --------------------------------------------
uint16_t port_adc_mv(void);

// ---- a console, in place of the dock's wire: USART1 both ways, PB12 out, PA8 in, 115200 baud --
// For a board that has those two pins at a serial port (ST's B-WBA5M-WPAN, through the debug
// probe's connector). Only in a build with POWER_WBA_CONSOLE, which switches on ST's log: its
// own warnings come out there too. Nothing waits: what does not fit in the queue (4 K) is lost.
// A character that comes in runs app_tick(). Nothing comes in while the processor is in Stop mode.
void port_console_init(void);
void port_console_write(const char* text, size_t length);
bool port_console_read(char* c);

// ---- radio ------------------------------------------------------------------------------
void port_radio_address(uint8_t address[6]);            // this node's
// The frame to send from now on, every interval_ms (20 at least). length 0: stop sending.
void port_radio_send(const uint8_t* frame, uint8_t length, uint16_t interval_ms);
// Listen for frames of `peer` for window_ms out of every interval_ms (equal: all the time).
// window_ms 0 or peer NULL: stop listening.
void port_radio_listen(const uint8_t peer[6], uint16_t interval_ms, uint16_t window_ms);

#ifdef __cplusplus
}
#endif
#endif
