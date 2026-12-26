// The e-stop remote: the red button, the pause button, the status screen and
// three lights, on one lithium cell. While there is a robot that is on it says
// twenty or more times a second where the red button is; when there is none
// it sleeps, and a button or the dock wakes it.
//
// What is decided is in power.logic (RemoteLogic), tested on a PC. What is on
// which pin, and what a board has at all, is its class in board.h: the build
// names it (POWER_REMOTE_BOARD). This file is the messages between the two;
// the processor and the radio are behind ../wba/port.h.
#include <cstring>
#include "port.h"
#include "board.h"
#include "../wba/store.h"
import power.aes;
import power.messages;
import power.logic;
import power.dock;
import power.screen;

#ifndef POWER_REMOTE_BOARD
#define POWER_REMOTE_BOARD RemoteWba54
#endif

namespace {
POWER_REMOTE_BOARD board;
RemoteLogic logic;

Pairing pairing;
Aes128 key;
uint8_t own_address[6];

// what the robot said last, and when
uint32_t session, counter;
RobotStatus robot;
uint32_t heard_count;
int8_t heard_rssi;
Heard heard;

// A session number is good for session_period_ms after the board has made the next one: a
// status has to be heard in that time, and when none has come for this long, a fifth of the
// time is not enough listening to count on it
inline constexpr uint32_t listen_hard_ms = 2000;
static_assert(listen_hard_ms + 1000 < session_period_ms);
int listening = -1;             // 0 not, 1 a fifth of the time, 2 all the time
bool sending;

// The board has a new pairing (from the dock): into the flash, with nothing
// on the air meanwhile, and in use from now on
void pairing_changed() {
    uint8_t record[pairing_record_size];
    pack(pairing, record);
    port_radio_send(nullptr, 0, 0);
    port_radio_listen(nullptr, 0, 0);
    listening = -1;
    sending = false;
    store_write(record, sizeof record);
    if (pairing.valid) key.set_key(pairing.key);
    heard.forget();
}
}  // namespace

// the dock's port: both ways. (ST's file has a handler of this name for its log; on the boards
// that have a dock and no log, wba.cmake gives that one another name. ST's card is the other way round.)
#ifndef POWER_WBA_CONSOLE
static_assert(POWER_REMOTE_BOARD::dock_port.port == UARTPort::USART_1);
extern "C" void USART1_IRQHandler(void) { board.dock_wire.interrupt(); }
#endif

extern "C" void app_radio_received(const uint8_t* frame, uint8_t length, int8_t rssi) {
    uint32_t said;
    RobotStatus status;
    if (!pairing.valid || !take_status_frame(key, frame, length, said, status)) return;
    if (!heard.ever || said != session) {
        session = said;         // a new session: count from the start
        counter = 0;
    }
    robot = status;
    heard.now(port_ms());
    heard_rssi = rssi;
    heard_count++;
}

extern "C" void app_init(void) {
    board.start();

    uint8_t record[pairing_record_size];
    port_radio_address(own_address);
    if (store_read(record, sizeof record)) pairing = unpack_pairing(record);
    if (pairing.valid) key.set_key(pairing.key);
    port_tick_period(20);
}

extern "C" void app_tick(void) {
    const uint32_t now = port_ms();
    const bool linked = heard.within(now, 3000);

    RemoteInputs in;
    in.now_ms = now;
    board.read(in);
    in.linked = linked;
    in.robot = robot;
    const RemoteOutputs out = logic.update(in);

    board.service(RemoteState{now, own_address, &pairing, pairing_changed, &in, &out, linked, robot, heard_rssi, heard_count, counter});

    // On the air: listening all the time until the robot is heard, then a fifth
    // of the time (its status comes ten times a second; one in a second is
    // enough here, and listening is what costs the cell), and all the time
    // again when none has come for two seconds: the session number is to be
    // had before the one in use runs out. The heartbeat every 20 ms once the
    // robot has given the session number to make it with.
    const bool radio = pairing.valid && out.radio_on;
    const int listen = !radio ? 0 : heard.within(now, listen_hard_ms) ? 1
                                                                      : 2;
    if (listen != listening) {
        if (listen == 0) {
            port_radio_listen(nullptr, 0, 0);
        } else {
            port_radio_listen(pairing.peer, listen == 1 ? 200 : 100, listen == 1 ? 40 : 100);
        }
        listening = listen;
    }
    if (radio && linked) {
        uint8_t frame[heartbeat_size];
        make_heartbeat(key, session, ++counter, out.status, frame);
        port_radio_send(frame, sizeof frame, 20);
        sending = true;
    } else if (board.beacon()) {
        // a test: the same frame with no robot to hear it (session 0, whatever key there is),
        // to see this radio on the air and how far it reaches
        uint8_t frame[heartbeat_size];
        make_heartbeat(key, 0, ++counter, out.status, frame);
        port_radio_send(frame, sizeof frame, 20);
        sending = true;
    } else if (sending) {
        port_radio_send(nullptr, 0, 0);
        sending = false;
    }

    board.light(lights(robot.state, linked, true, out.radio_on, now));
    board.show(ScreenData{linked ? robot : RobotStatus{}, out.status, linked, true}, now);

    port_allow_stop(board.may_stop(in, out));
    port_tick_period(board.tick_ms(in, out));
}
