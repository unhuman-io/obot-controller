// The power board's radio processor: the one part of the robot that is always
// powered. It sleeps, listens for the remote for a moment
// every second, and watches the power button; it starts the converters (and
// with them the main controller, ../main); it hears the remote's red button
// and holds the motor bus off, by a line of its own, whenever it does not hear
// it say "out"; it draws the status screen and drives the three lights.
//
// What is decided is in power.logic (ControllerLogic), tested on a PC. What is
// on which pin is the board's class in board.h: the build names it
// (POWER_RADIO_BOARD). This file is the messages between the two; the
// processor and the radio are behind ../wba/port.h.
#include <cstring>
#include "port.h"
#include "board.h"
#include "../wba/store.h"
#include "../../bootloader/bootloader_relay.h"
#include "../../bootloader/bootloader_serial.h"
import power.aes;
import power.messages;
import power.logic;
import power.dock;
import power.screen;

#ifndef POWER_RADIO_BOARD
#define POWER_RADIO_BOARD ControllerWba54
#endif

namespace {
POWER_RADIO_BOARD board;
ControllerLogic logic;

Pairing pairing;
Aes128 key;
uint8_t own_address[6];

// what the remote said last, and when
Sessions sessions;
RemoteStatus remote;
Heard heard;

// the main controller
LinkReceiver from_main;
MainReport main_report;
Heard main_heard;

// the dock
LinkReceiver from_dock;
DockBoard dock;
uint32_t dock_ms;
bool dock_seen, dock_wants_charge;

uint16_t battery_cv;
uint32_t measured_ms, reported_ms, sent_ms;
int listening = -1;             // 0 not, 1 a window a second, 2 all the time

// `fresh`: nothing of the sessions before is taken any more
void new_session(bool fresh) {
    uint32_t random;
    if (!port_random(&random)) {
        sessions.none(port_ms());       // and with it no heartbeat is taken: tried again at the next tick
    } else if (fresh) {
        sessions.start(random, port_ms());
    } else {
        sessions.next(random, port_ms());
    }
}

void pairing_changed() {
    uint8_t record[pairing_record_size];
    pack(pairing, record);
    // the flash and the radio do not share time well: nothing on the air while it is written
    port_radio_send(nullptr, 0, 0);
    port_radio_listen(nullptr, 0, 0);
    listening = -1;
    store_write(record, sizeof record);
    if (pairing.valid) key.set_key(pairing.key);
    heard.forget();
    new_session(true);
}

// Requests of obot3/bootloader/bootloader_protocol.h, which the main controller passes on from the
// can bus. One for this processor is answered (ENTER: and then it resets into its bootloader,
// ../boot/boot.cpp); one for the remote goes on to the dock's wire, and what the remote answers
// goes back to the main controller as it is.
uint32_t boot_ms;
bool boot_seen;

void boot_request(const uint8_t* payload, std::size_t length, uint32_t now) {
    uint8_t request[sizeof(BootloaderRequest)], frame[bootloader_serial_max];
    if (length > sizeof request) return;
    std::memcpy(request, payload, length);
    BootloaderReply reply;
    bool enter;
    switch (bootloader_application(request, length, true, reply, enter)) {
        case BootloaderFor::NOBODY:
            return;
        case BootloaderFor::HERE:
            board.link_write(frame, bootloader_serial_frame(BOOTLOADER_SERIAL_REPLY, reinterpret_cast<const uint8_t*>(&reply),
                                                            bootloader_reply_size(reply.length), frame));
            if (enter) {
                board.link_flush();     // the reply goes out first
                port_enter_bootloader();
            }
            break;
        case BootloaderFor::BEHIND:
            board.dock_wire.write(frame, bootloader_serial_frame(BOOTLOADER_SERIAL_REQUEST, request, length, frame));
            break;
    }
    boot_ms = now;
    boot_seen = true;
}

void dock_poll(uint32_t now) {
    uint8_t byte;
    board.dock_wire.poll();
    while (board.dock_wire.read(byte)) {
        if (!from_dock.put(byte)) continue;
        if (from_dock.kind() == BOOTLOADER_SERIAL_REPLY) {      // the remote's, or its bootloader's: to the main controller
            uint8_t frame[bootloader_serial_max];
            board.link_write(frame, bootloader_serial_frame(BOOTLOADER_SERIAL_REPLY, from_dock.payload(), from_dock.length(), frame));
            continue;
        }
        if (from_dock.kind() == BOOTLOADER_SERIAL_REQUEST) continue;
        uint8_t random[16], reply[link_frame_max];
        bool random_ok = true;          // a key is made of random bytes or not at all
        for (int k = 0; k < 4; k++) {
            uint32_t word;
            random_ok = port_random(&word) && random_ok;
            std::memcpy(random + 4 * k, &word, 4);
        }
        bool changed, docked, wants;
        const std::size_t length = dock.receive(from_dock.kind(), from_dock.payload(), from_dock.length(), own_address, random_ok ? random : nullptr, pairing, changed, docked,
                                                wants, reply);
        if (docked) {
            dock_seen = true;
            dock_wants_charge = wants;
            dock_ms = now;
        }
        if (changed) pairing_changed();
        if (length != 0) board.dock_wire.write(reply, length);
    }
    if (dock_seen && now - dock_ms > 3000) dock_seen = dock_wants_charge = false;
}
}  // namespace

// the link's interrupt: the main controller's bytes, taken as they come
static_assert(POWER_RADIO_BOARD::link.port == UARTPort::LPUART_1);
extern "C" void LPUART1_IRQHandler(void) { board.link_interrupt(); }
// the dock's: both ways (ST's file has a handler of this name for its log, which these boards
// do not have: wba.cmake gives that one another name)
static_assert(POWER_RADIO_BOARD::dock_port.port == UARTPort::USART_1);
extern "C" void USART1_IRQHandler(void) { board.dock_wire.interrupt(); }

extern "C" void app_radio_received(const uint8_t* frame, uint8_t length, int8_t) {
    RemoteStatus status;
    if (!pairing.valid || !sessions.take(key, frame, length, status)) return;
    remote = status;
    heard.now(port_ms());
}

extern "C" void app_init(void) {
    board.start();
    if (board.resumed) logic.resume(port_ms());

    uint8_t record[pairing_record_size];
    port_radio_address(own_address);
    if (store_read(record, sizeof record)) pairing = unpack_pairing(record);
    if (pairing.valid) key.set_key(pairing.key);
    new_session(true);
    port_tick_period(20);
}

extern "C" void app_tick(void) {
    const uint32_t now = port_ms();
    uint8_t byte;
    while (board.link_read(byte)) {
        if (!from_main.put(byte)) continue;
        if (from_main.kind() == link_kind_main && from_main.length() == main_report_size) {
            main_report = unpack_main_report(from_main.payload());
            main_heard.now(now);
        } else if (from_main.kind() == BOOTLOADER_SERIAL_REQUEST) {
            boot_request(from_main.payload(), from_main.length(), now);
        }
    }
    dock_poll(now);
    if (now - measured_ms >= 500 || measured_ms == 0) {
        battery_cv = board.battery_cv();
        measured_ms = now;
    }

    ControllerInputs in;
    in.now_ms = now;
    in.power_button = !board.power_button.read();
    in.pair_button = !board.pair_button.read();
    in.remote_fresh = heard.within(now, heartbeat_timeout_ms);
    in.remote = remote;
    in.main_fresh = main_heard.within(now, main_timeout_ms);
    in.main = main_report;
    in.dock_charge_wanted = dock_wants_charge;
    in.battery_cv = battery_cv;
    const ControllerOutputs out = logic.update(in);

    board.bus_kill.write(!out.bus_kill);        // open drain: high lets go
    board.converters(out.converters_on);

    if (out.forget_remote && pairing.valid) {
        pairing = Pairing{};
        pairing_changed();
    }
    // The session number (see power.messages): a new one every few seconds, with the one before
    // still good for the remote that has not heard of it yet. And one new one at once, with
    // nothing from before taken, when the remote has been silent for a second: a remote that
    // started again and counts from 1 is taken again.
    static bool silent;
    const bool silent_now = heard.ever && now - heard.at > 1000;
    if (silent_now && !silent) {
        new_session(true);
    } else if (sessions.due(now)) {
        new_session(false);
    }
    silent = silent_now;

    const bool on = out.converters_on;
    if (on && out.tell_main && now - reported_ms >= 50) {       // to the main controller, 20 a second
        uint8_t frame[link_frame_max];
        board.link_write(frame, make_link_frame(out.report, frame));
        reported_ms = now;
    }
    // On the air: our status every 100 ms while the robot is on and every second
    // while it is off; listening all the time while on, 30 ms of every second off.
    const int listen = !pairing.valid ? 0 : on ? 2
                                               : 1;
    if (listen != listening) {
        if (listen == 0) {
            port_radio_listen(nullptr, 0, 0);
            port_radio_send(nullptr, 0, 0);
        } else {
            port_radio_listen(pairing.peer, listen == 2 ? 100 : 1000, listen == 2 ? 100 : 30);
        }
        listening = listen;
        sent_ms = now - 1000;
    }
    if (pairing.valid && now - sent_ms >= (on ? 100u : 1000u)) {
        uint8_t frame[status_frame_size];
        make_status_frame(key, sessions.current, out.status, frame);
        port_radio_send(frame, sizeof frame, on ? 100 : 1000);
        sent_ms = now;
    }

    board.light(lights(out.status.state, in.remote_fresh, false, true, now));
    board.display.update(ScreenData{out.status, remote, in.remote_fresh, false}, now);

    // Off, nothing pressed, nobody on the dock: asleep between the radio's
    // windows, awake twice a second for the display. Else: every 20 ms, clocks on.
    const bool idle = !on && !in.power_button && !in.pair_button && !dock_seen;
    port_allow_stop(idle);
    // (while a program is on its way through: every 2 ms, as each request waits for this to come round)
    const bool loading = boot_seen && now - boot_ms < 2000;
    port_tick_period(idle ? 500 : loading ? 2
                                          : 20);
}
