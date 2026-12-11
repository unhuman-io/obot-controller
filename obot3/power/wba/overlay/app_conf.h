// The configuration of ST's BLE_BeaconHCI example (STM32CubeWBA), which the
// radio firmware of the power board and of the remote is built on, with what
// is different here. ST's own file is included unchanged from the package
// (#include_next) and the differences follow it.
#ifndef POWER_APP_CONF_H
#define POWER_APP_CONF_H
#include_next "app_conf.h"

// ST's application (app_ble.c) starts one of its beacons at the end of its
// start-up; asked for the iBeacon it calls IBeacon_Process(), and that is
// ours (port.c): it starts our application instead.
#undef CFG_BEACON_TYPE
#define CFG_BEACON_TYPE (CFG_IBEACON_TYPE)

// The transmitter's supply (VDDRFPA) is at the full supply voltage: on our
// boards with the STM32WBA54 it is wired so, and in the STM32WBA5MMG module
// too (ST's projects for its module board, B-WBA5M-WPAN, say table 0). ST's
// Nucleo board, which the example is for, feeds it from the switching
// regulator instead (table 1).
#undef CFG_RF_TX_POWER_TABLE_ID
#define CFG_RF_TX_POWER_TABLE_ID (0)

// A console (port.h): ST's log on USART1, PB12 / PA8, which the console's
// text and characters go through. Only where the build asks for it.
// Such a build is for the bench: the debugger stays connected as well, also
// through Stop mode. (Without it ST's start-up gives the two debug pins up,
// and a probe gets in only with the reset line: "connect under reset".)
#ifdef POWER_WBA_CONSOLE
#undef CFG_LOG_SUPPORTED
#define CFG_LOG_SUPPORTED (1U)
#undef CFG_DEBUGGER_LEVEL
#define CFG_DEBUGGER_LEVEL (2)
#endif

// Sleep between radio events and timers in Stop 1: the pins keep their
// levels (the bus kill line, the converter enables, the display's lines) and
// every peripheral its settings. Standby would lose both.
#undef CFG_LPM_STANDBY_SUPPORTED
#define CFG_LPM_STANDBY_SUPPORTED (0U)
#undef CFG_LPM_STDBY_SUPPORTED
#define CFG_LPM_STDBY_SUPPORTED (0U)

#endif
