# Power board and e-stop remote

Firmware for the two boards of `obot-cad/electronics`: the power / controller board on the robot's
deck, and the wireless e-stop remote. Three processors, three programs:

| Program | Processor | Where | Does |
|---|---|---|---|
| `power_main` | STM32G564RET6 | power board | measures battery, motor bus and the computer's supplies; switches the 12 V output and its half of the bus eFuse's enable; CAN |
| `power_radio` | STM32WBA54CGU6 | power board | always powered: power button, remote, dock, display, lights; starts the converters (and so `power_main`); its own line to hold the bus off |
| `power_remote` | STM32WBA54CGU6 | remote | red button (two contacts), pause button, display, lights, one lithium cell |

The two radio programs are also built for other boards (`Boards` below): the same circuits with
the STM32WBA5MMG module, as they were first drawn, and the remote's program for ST's evaluation
card of that module, `power_remote_evb`, to try it on the bench before a board is there.

**None of it has run on hardware**: the remote (rev B) is ordered, the power board is not built. What decides anything (when the
bus is on, what a button means, what goes over the air and whether it is believed, the pairing,
the screens) is in modules without hardware in them and is tested on a PC. The rest is compiled,
by gcc and by clang, and has never met a board. `Open points` below lists what was assumed.

## How it behaves

- **Off.** Only the radio processor is powered (from the battery, through a micropower regulator),
  asleep in Stop mode. Twice a second it wakes for a moment to keep the display alive; once a
  second it says its status on the air and listens for 30 ms. The power button wakes it at once.
- **On**: the power button (short press), or PAUSE held on the remote. The radio processor starts
  the 12 V converter; the 5 V converter follows the 12 V rail by itself (on above about 7.9 V,
  off below about 6.3 V), which powers the main controller; the computer's 12 V output follows.
- **A processor that resets does not take the computer's supply away** (its watchdog, a new
  program, a debugger's short reset). The two enables that matter are held by capacitors while a
  pin is let go, and each processor takes its line up again as the first thing it does:

  | Line | Held for, pin let go | The pin still reads "was on" for | Who takes it up again |
  |---|---|---|---|
  | 12 V converter (`DCDC_ON`, radio processor; the 5 V converter follows) | about 0.2 s (0.14 to 0.3) | 40 ms at least | the radio processor's bootloader, on every start, before it decides anything; the program then finds the pin driven |
  | computer's 12 V output (`OUT12_ON`, main controller) | about 0.18 s (0.15 to 0.24) | 50 ms at least | the main controller, before it sets up its clocks |

  The radio processor then says nothing to the main controller until it has heard it (the main
  controller leaves the computer's supply as it is while it hears nothing): the computer has its
  supply, so the robot is on again, stopped and paused; it has not, so only the remote's
  charging was on. A line driven low is off in 2 to 5 ms as before, and after a power-on
  everything starts off. The motor bus has no such hold: any reset is "bus off". The times are
  worked out from the parts' datasheets, with the capacitors' tolerance; nothing is measured.
  This needs the power board with those parts (obot-cad: 4.7 uF and 37.4k on the 12 V
  converter's enable, the 5 V converter's enable from the 12 V rail, 2.2 uF on the 12 V
  output's enable); `V5_ON` is open drain now and can only hold the 5 V converter off.
- **The motor bus** is on only while both processors agree. The radio processor lets go of the
  eFuse's enable only while an authenticated message from the paired remote, saying its red
  button is out, is less than 300 ms old; the main controller drives the same line high only
  while the radio processor, heard in the last 300 ms, allows it and the battery is in range. So a
  remote that is out of range, flat or broken, a wire off the red button, a power monitor that
  does not answer (no voltage to judge by), either processor hanging (the main controller has a
  watchdog; a processor in reset drives nothing): bus off.
- **Pause.** After anything that took the bus away the robot is *paused*: letting the red button
  out powers the motors, it does not make them move. PAUSE on the remote toggles it. Pause is a
  bit in the status frame on the CAN bus; the bus stays powered.
- **Off again**: the power button held, or PAUSE held on the remote. The bus goes at once, the
  computer is told (status frame) and keeps its supply for 20 s.
- **The remote** sleeps whenever no robot that is on hears it and nothing was pressed for 30 s.
  A button or the dock wakes it.
- **Pairing is putting the remote on the dock.** The two exchange a key over the dock's data
  contact (`common/dock.cppm`). The pairing button on the board, held 5 s, forgets the remote.
- **Both displays** show the same screen (`common/screen.cppm`): what the robot is doing, its
  battery, the bus, the computer, the remote's cell. The lights: green run, yellow pause, red
  stop, red blinking fault, blue starting / shutting down / looking for the robot.

A wireless stop is a convenience, not a safety-rated function.

## Over the air

No Bluetooth connection, no pairing in the Bluetooth sense. Each node advertises one small frame
again and again (a non-connectable advertisement with the frame as manufacturer data) and
listens only for the other's address (the link layer's accept list):

- remote: a heartbeat every 20 ms: a counter, the red button, pause presses, its cell;
- board: its status every 100 ms (every second while off): a session number, the robot's state.

Every frame ends in a CMAC (AES-128) with the key from the dock. The session number is a random
number of the board's, a new one every 5 s and at once when the remote has been silent for a
second; the remote has to use the newest that it has heard and to count upwards within it. The
one before stays good until the remote is heard with the new one, for 5 s more at the most. A
frame recorded earlier is therefore worth nothing, and one that somebody keeps back to send it
later, when the red button is in, is worth nothing after 10 s at the most (`Sessions` in
`common/messages.cppm`). Without a random number from the radio's generator there is no session
and no new key: nothing is taken until there is one.

Listening is what costs: the board listens all the time while the robot is on and 3 % of the
time while it is off; the remote all the time until it hears the robot and then a fifth of it,
and all the time again when it has heard no status for 2 s, so that it has the next session
number in time. How often that is on the air is not measured yet.

## Layout

    common/     no hardware: frame (display bytes), font, screen, aes (AES-128, CMAC), messages,
                logic (the three state machines, buttons, lights), dock (pairing), ina228,
                console (the bench card's commands and its text), queue, store (the record
                in the flash)
    test/       run.sh: builds common/ for the host and runs test_power.cpp, then starts the
                radio programs' boards against stand-in registers (test_boards.cpp, fake/);
                g++ 14 or newer
    main/       power_main: bare metal, in the style of the other obot3 firmware (constexpr init
                structs, device modules of motorlib, coroutine tasks); a UART and an I2C module
    wba/        the radio processors. gpio, uart, spi, flash (.cppm): their pins, wake-up
                lines, UARTs, SPI and flash by the registers, in the same style. display.h,
                store.h: the display and the record on top of those. port.h and port.c: what
                goes through ST's code (radio, time, sleep, the shared ADC, the bench console).
                wba.cmake; overlay/: two of ST's configuration headers, extended
    radio/      power_radio: board.h (its boards), radio_app.cpp
    remote/     power_remote: board.h (its boards), remote_app.cpp
    boot/       the radio processors' bootloader (boot.cpp), its linker script, join.cmake
    tools/      robot_end.py: the robot's end of the radio link on a Linux computer, for the bench

### ST's code and ours on the radio processors

ST's Bluetooth LE link layer comes as a library with an example around it, and both are written
on ST's HAL: the clocks, the RTC and timer server, the low power manager. That part is compiled
from ST's package as it is and stays theirs. Everything of the processor that is ours to drive
is written the way `power_main` and the motor firmware are, without the HAL:

| What | Where | How |
|---|---|---|
| pins, wake-up lines (EXTI) | `wba/gpio.cppm` | one constant table for a board (`GPIOInit`); the register values are worked out by the compiler; two nets on one pin, or two wake-up pins with one number, stop the build |
| LPUART1, USART1 (also one wire) | `wba/uart.cppm` | `UARTInit` as a template argument, as `main/uart.cppm` |
| SPI3 to the display | `wba/spi.cppm` | `SPIInit` |
| flash: erase a page, program 16 bytes | `wba/flash.cppm` | as motorlib's `device.flash` |

They use ST's register header (`stm32wbaxx.h`: names and addresses, no code), which the build
has anyway. Still through ST's code, in `wba/port.c`, because that code owns the thing: the radio
(HCI commands), the timer server and sequencer, the low power manager, the ADC (the radio
measures its temperature with it, and ST's ADC controller shares it out), and on the bench card
the console, which is ST's log port. None of our files calls a HAL function.

## Boards

What is on which pin, and what a board has at all, is a class in `radio/board.h` or
`remote/board.h`. The board that is built is the base class; another board is a class derived
from it that says only what is different. The applications are the same for all of them, and the
build names the class (`wba/wba.cmake`):

| Program | Class | Board | Processor |
|---|---|---|---|
| `power_radio` | `ControllerWba54` | power board rev B (`obot-cad electronics/controller/chip`) | STM32WBA54CGU6 |
| `power_remote` | `RemoteWba54` | e-stop remote rev B (`electronics/estop/chip`) | STM32WBA54CGU6 |
| `power_radio_module` | `ControllerModule` | power board rev A, not built | STM32WBA5MMG |
| `power_remote_module` | `RemoteModule` | e-stop remote rev A, not built | STM32WBA5MMG |
| `power_remote_evb` | `RemoteEvb` | ST's B-WBA5M-WPAN | STM32WBA5MMG |

The module is an STM32WBA55 with its crystals and antenna. Between the two processors:

- **Pins.** One differs: the green light is on PA6 with the chip (its package has no PA4) and on
  PA4 with the module. That is all `ControllerModule` and `RemoteModule` say.
- **Supply.** The STM32WBA54 has no switching regulator. ST's example switches the STM32WBA55's
  on; for the STM32WBA54 that line is left out (`wba/wba54.h`) and the chip stays on its linear
  regulator (obot-cad's figures for it: 10.5 mA sending at 0 dBm, 7.9 mA receiving).
- **Crystals.** ST's start-up looks in the processor for a stored trim value of the 32 MHz
  crystal, which the module is expected to come with. A bare chip has none, and the start-up
  then uses its own default (`Open points`).

### On ST's B-WBA5M-WPAN (`power_remote_evb`)

The card (MB2131, UM3450) is the module with one button (B2, PC13), one light (LD1, PA1) and a
serial port at the debug connector. It has no red button, no dock, no cell and no display: a
console stands in for them. The remote's logic, its messages, the radio, the pairing record in
the flash and the sleep are the same code as on the remote.

- **Connect** an STLINK-V3 to CN3 (STDC14); the USB-C socket only powers the card. The probe
  gives the PC the debug port and a serial port: 115200 baud, 8N1. `?` lists the commands.
- **Flash** `power_remote_evb_full.bin` at 0x08000000 the first time: the bootloader and the
  program, for instance
  `STM32_Programmer_CLI -c port=SWD -w power_remote_evb_full.bin 0x08000000 -rst`. (The `.elf`
  and the plain `.bin` are the program alone, which starts at 0x08004000.)
- **After that** the serial port loads a new program: `boot` at the console, or just
  `scripts/load_can.py --serial /dev/ttyACM0 --address 0x8004000 --file power_remote_evb.bin`,
  which types it. LD1 blinks while the card is in its bootloader.
- **B2** is the PAUSE button. **LD1** is lit whenever any of the remote's three lights would be.
- **Console**: `s` pushes and releases the red button, `w` takes a wire off it, `p` and `h`
  press and hold PAUSE, `d` puts it on the dock, `c 3600` sets the cell's voltage, `i` says what
  is going on. A line is printed whenever the button, the link or the robot's state changes.
- **Pairing** is typed in, since there is no dock: `pair <address> <key>` with the other end's
  radio address (as `i` prints it there) and 32 hex digits of key. `unpair` forgets it.
- **`beacon`** puts the heartbeat on the air every 20 ms without a robot to hear it (session 0):
  a phone's Bluetooth scanner shows the card's address with 17 bytes of manufacturer data
  (company 0xFFFF) whose first four count up. The first thing to try: it shows the radio works.
- **`sleep`** allows Stop mode once the radio is off (30 s after the last press, with no robot).
  The console hears nothing while the card is asleep; B2 wakes it for another 30 s.
- This build keeps the debugger connected, also in Stop mode, and prints ST's own warnings on
  the same port. The builds for our boards give the debug pins up to save current: a probe gets
  in with the reset line ("connect under reset").

### The robot's end on a Linux computer (`tools/robot_end.py`)

Until there is a power board, a computer with Bluetooth LE can be the robot's end of the link:
it says the status frame ten times a second, listens for the heartbeat, and prints what the
remote says and what the robot would do. It needs Python 3.6 or newer and nothing else, and root
(it gives the adapter HCI commands on a raw socket, next to whatever else uses the adapter).

    sudo obot3/power/tools/robot_end.py
    this end: hci0, 00:11:22:33:44:55
    at the remote's console:   pair 00:11:22:33:44:55 3f0c...      <- type this line at the card
    listening
        0.01  remote: not heard  ->  robot STOP
       12.40  remote: button OUT, pause presses 0, cell 3900 mV (level 4), -48 dBm  ->  robot PAUSE
       15.02  remote: button OUT, pause presses 1, cell 3900 mV (level 4), -47 dBm  ->  robot RUN

(The last two lines are what is expected, not something seen: no card has been on the air yet.)
After `pair`, press B2 once: the card listens for 30 s after a press, hears the computer and
stays awake. Then B2 toggles PAUSE and RUN, `s` at the card's console is the red button, and
stopping the program is the robot going out of range. `--key` takes the key of an earlier run,
so the card need not be paired again; `--listen 10` only listens and shows who sends our kind of
advertisement, which is the check for a card that runs `beacon`.

Its rules are the board's (`ControllerLogic`), the part of them that needs no board: the red
button out is PAUSE, a press toggles, the button in or silence for 300 ms is STOP, a new session
number every 5 s and after a second of silence. It is always "on": PAUSE held is shown and nothing more.
The frames are the same bytes as the firmware's: both tests make the same two and compare them
with the same hex strings.

Tried on the AGX Orin (Realtek RTL8822CE, Bluetooth 5.1, kernel 6.8): it advertises, hears the
neighbourhood's advertisements at the same time, and stops cleanly. The Jetson Nano r1 has an
Intel adapter with Bluetooth LE as well (not tried: it was off); tv has no Bluetooth.

## Loading programs: the bootloaders

Every processor is loaded with the one protocol of `obot3/bootloader/bootloader_protocol.h`
(INFO, ERASE, WRITE, READ, CRC, RESET, ENTER; a reply to every request), which the motor boards'
can bootloader already had. What is done with a request is one piece of code for all of them
(`bootloader_load.h`); a processor adds its flash and a transport.

| Processor | Bootloader | Transport | From the can bus |
|---|---|---|---|
| power board, main controller | none yet | (can fd) | node 0x70, route 0 |
| power board, radio processor | `power_radio_boot`, 16 K | the UART to the main controller, 115200 | node 0x70, route 1 |
| remote | `power_remote_boot`, 16 K | the dock's data contact, one wire, 115200 | node 0x70, route 2 |
| ST's card | `power_remote_evb_boot`, 16 K | USART1 at the debug connector, 115200 | (a PC's serial port) |

- **A serial frame** is the processors' own: `0xA5 | kind | length | request or reply | CRC-16`,
  kinds 0x10 and 0x11. So bootloader traffic and the reports share the link and the dock's wire.
- **The way through** is the applications: one that gets a request with a `route` other than 0
  takes one off and sends it on to the processor behind it, and passes the reply back
  (`bootloader_relay.h`). The main controller does that between the can bus and the link, the
  radio processor between the link and the dock. They keep nothing between request and reply.
- **Why the applications and not the bootloaders**: a processor in its bootloader does not run
  its board. The radio processor's switches the converters, which are the main controller's
  supply; the main controller's switches the computer's 12 V. A bootloader that passed requests
  on would have switched off what sends them.
- **A bootloader loads only its own processor**, in place, from 0x08004000. An application
  answers a request for itself with "this is the application", and an ENTER by resetting into
  its bootloader. The radio processor's bootloader switches the converters on (the 12 V one;
  the 5 V one follows), so that the main controller is there to pass requests on; the bus stays
  off.
- **In**: an ENTER request (the console's `boot` on ST's card), a reset by a watchdog, or no
  program in the flash. **Out**: a RESET request.

      scripts/load_can.py --can_id 0x70 --route 2 --address 0x8004000 --file power_remote.bin
      scripts/load_can.py --can_id 0x70 --route 1 --address 0x8004000 --file power_radio.bin

What this cannot do, and what is not there:

- **From the robot's own computer** the remote and the radio processor can be loaded, as far as
  the design goes: when the radio processor resets into its bootloader and out of it, the 12 V
  converter's enable is held for 0.14 s at least and its bootloader takes it up again within
  milliseconds (see `How it behaves`); the main controller leaves the computer's output on
  while the radio processor is silent, and passes the requests on. The motor bus is off for as
  long as it takes. This is from datasheet values and has not run on a board: load the radio
  processor from a PC with its own power the first time, and watch the 12 V rail.
- **The main controller's own load still drops the computer's 12 V output**: it has no
  bootloader, and ST's loader in its ROM (which the radio processor can start with `G5_BOOT`)
  does not drive `OUT12_ON`, so the output goes off about 0.2 s after its reset. A bootloader of
  its own would take the line up as the program does.
- **ENTER is taken at any time**, as on the motor boards: sent to the radio processor while the
  robot runs, it stops the robot.
- **The main controller has no bootloader**: motorlib has no flash module for the STM32G564
  yet. Until then it is loaded through its debug pads.
- **No watchdog is started by these bootloaders** (the motor boards' starts one): the radio
  programs sleep for long stretches and do not feed one. A program that hangs is therefore not
  brought back to its bootloader; the debug pads are.
- **The dock's wire now runs at 115200 baud** for everything, pairing included (it was 2400),
  with the port's interrupt. The series resistors and the pull-up allow it on paper.

## Building

`power_main` is built with the rest of obot3 (`cmake --preset gcc` or `llvm`, target
`power_main.elf`).

The two radio programs need ST's STM32CubeWBA package, which is not in this repository:

    obot3/power/fetch_stm32cubewba.sh                   # v1.11.0, 750 MB, to ~/src/STM32CubeWBA
    cmake --preset gcc -DSTM32CUBE_WBA=$HOME/src/STM32CubeWBA
    cmake --build --preset gcc -t power_radio_full -t power_remote_full -t power_remote_evb_full

For each program that gives `<name>.bin` (the program, linked for 0x08004000), `<name>_boot.bin`
(its bootloader) and `<name>_full.bin` (both, for a blank processor at 0x08000000).

They are built on ST's example `BLE_BeaconHCI`: its start-up (clocks, RTC, timer server, low
power manager) and ST's Bluetooth LE link layer, used through HCI commands only. ST's code is
compiled once for each processor. ST's files are
compiled from the package unchanged and none is copied here; ST's licence for them (SLA0044)
allows their use on ST's processors. See `wba/wba.cmake` for exactly what is taken from where.

    obot3/power/test/run.sh                             # the tests; a second argument: a directory for pictures of the screens
    obot3/bootloader/test/run.sh                        # the bootloaders' common code, and load_can.py loading through it

The tests are two programs and a script. `test_power.cpp` is the logic, the messages, the
screens. `test_boards.cpp` starts each board class of the radio programs with variables in place
of the processor's registers and compares every pin, the wake-up lines and the ports' settings
with a second list written from obot-cad's design files. `tools/robot_end.py --self-test` is
the Python end's frames and rules.

## On the CAN bus

`power_main` is an obot node at address 0x70: it answers the enum request (`obot3_power`) and
sends a status frame ten times a second (`make_can_status` in `common/messages.cppm`: state,
faults, pause, voltages, currents, energy).

## Open points

Assumed, to be checked on the first board:

- **Radio processor pins**: alternate functions are those ST's own examples use on the same pins
  (SPI3 on PA0 / PB8: AF6, LPUART1 on PB5 / PA10: AF8, USART1 on PB12: AF7, PA1 = ADC channel 8);
  obot-cad checks the functions themselves against ST's pin data for both processors. A pin a
  board's table does not name is made analog, the debugger's two included (but on the bench card).
- **Radio processor, by its registers**: the SPI (ST's newer kind: a transfer is counted and
  started), the flash (16 bytes at a time, four words without an interrupt between them), the
  wake-up lines and the UARTs are written from ST's register header and reference manual, with
  ST's driver as the example to follow. The test on the PC checks what is written to the
  registers, not that the processor does with it what is meant.
- **ST's example is for the Nucleo board with the STM32WBA55.** For the module: the start-up
  file, linker script, device name and power table of ST's project for its module card. For
  the STM32WBA54: ST's header for it, the example's start-up file (the interrupts are the same),
  the same linker script (the memory is the same), no switching regulator, power table 0
  (VDDRFPA is at 3.0 V on our boards). No radio has been on the air.
- **STM32WBA54, the 32 MHz crystal**: nothing is stored in a bare chip to trim it, so ST's
  start-up uses its default (0x0C), made for the crystal on the Nucleo board. Ours is the
  NX2016SA the datasheet names; its frequency on our board is to be measured, and the value set
  if it is off (Bluetooth allows 50 ppm in all).
- **STM32WBA54, the 32 kHz crystal**: ST's start-up drives it at "medium low", as on the Nucleo
  board. Ours (ABS06-107, 4 pF) was chosen to run at the lowest drive; whether it starts and
  stays within its drive level at this one is to be checked.
- **B-WBA5M-WPAN**: B2 is taken to read high when pressed and to need a pull-down (as ST's
  board support package sets it up), LD1 to be lit when low (UM3450).
- **Stop mode with our peripherals**: LPUART1, USART1 and SPI3 are only used with Stop mode
  switched off; the two UARTs run from the 16 MHz internal oscillator, assumed to stay on then.
- **Sleep current** has not been measured, nor the 30 ms a second of listening against the
  0.1 mA the board's standby supply was planned for.
- **INA228**: register meanings from the datasheet; ranges 163.84 mV (battery, 2 mOhm: the bus
  eFuse's limit of 27.5 A is 55 mV) and 40.96 mV (outputs).
- **The pack** is 10 cells, 32 to 42 V (obot-cad `electronics/README.md` section 19). The bus is
  off below 32.0 V (on again at 33.5 V) and above 42.5 V (on again at 42.0 V); the per cent is
  from the voltage alone, 33.0 V empty to 41.5 V full. Whether 32.0 V is above where the pack
  switches itself off, and what the motors' load does to its voltage, is not known.
- **STM32G564**: the independent watchdog is assumed to start its own 32 kHz oscillator, as on
  other STM32. ADC clock 17.5 MHz (its limit was not looked up). No serial number in the enum.

Not written:

- the battery pack's data line (protocol unknown);
- a bootloader for the main controller (see `Loading programs`);
- obot3's text api and debug monitor in `power_main`;
- charging the remote while the robot is off works by starting the converters (the main
  controller then runs too); nothing limits how long;
- the main controller's CAN status has no sender-side check that the computer has shut down
  before its supply goes.
