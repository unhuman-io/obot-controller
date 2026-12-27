// Fuzz test of the USB device (usb/usb_device.cppm, usb_control.cppm): a host
// that sends anything, in any order, and an application that sends meanwhile
#include <vector>
#include "fuzz.h"
import usb.device;

using Bytes = std::vector<uint8_t>;
enum class Type { NONE,
                  BULK,
                  CONTROL };
enum class State { DISABLED,
                   STALL,
                   NAK,
                   VALID };
struct Endpoint {
    Type type = Type::NONE;
    State tx = State::DISABLED, rx = State::DISABLED;
    Bytes out, in;
};

// The peripheral: it takes what the device does with it, and says what must not be done
struct Port {
    static constexpr uint32_t packet_size = 64, packet_time_us = 60;
    static constexpr Type bulk = Type::BULK, control = Type::CONTROL;
    static inline Endpoint endpoint[3];
    static Endpoint& at(int e) {
        REQUIRE(e >= 0 && e < 3);
        return endpoint[e];
    }
    static void set_address(uint8_t a) { REQUIRE(a < 128); }
    static void open(int e, Type type) { at(e) = Endpoint{.type = type, .tx = State::NAK, .rx = State::VALID, .out = {}, .in = {}}; }
    static void close(int e) { at(e).tx = at(e).rx = State::DISABLED; }
    static void tx_start(int e, const uint8_t* data, uint32_t length) {
        REQUIRE(length <= packet_size);
        REQUIRE(at(e).tx == State::NAK || (e == 0 && at(e).tx == State::STALL));    // not onto a packet that is still there
        at(e).out.assign(data, data + length);      // a copy on the heap: reads all of it
        at(e).tx = State::VALID;
    }
    static bool tx_newest(int e, const uint8_t* data, uint32_t length) {
        REQUIRE(length <= packet_size);
        if (at(e).tx != State::NAK && at(e).tx != State::VALID) return false;
        at(e).out.assign(data, data + length);
        at(e).tx = State::VALID;
        return true;
    }
    static bool tx_cancel(int e) {
        if (at(e).tx != State::VALID) return true;
        at(e).tx = State::NAK;
        return false;
    }
    static uint32_t rx_length(int e) { return at(e).in.size(); }
    static void rx_read(int e, uint8_t* data, uint32_t length) {
        REQUIRE(length <= at(e).in.size());
        if (length != 0) std::memcpy(data, at(e).in.data(), length);
    }
    static void rx_accept(int e) { at(e).rx = State::VALID; }
    static void tx_stall(int e) { at(e).tx = State::STALL; }
    static void rx_stall(int e) { at(e).rx = State::STALL; }
    static bool tx_open(int e) { return at(e).tx == State::NAK; }
    static bool tx_stalled(int e) { return at(e).tx == State::STALL; }
    static bool rx_stalled(int e) { return at(e).rx == State::STALL; }
    static void tx_restart(int e) { at(e).tx = State::NAK; }
    static void rx_restart(int e) { at(e).rx = State::VALID; }
};

static uint32_t text_length, command_length;
constexpr USBApplication application = {
    .string = [](USBString which) -> const char* {
        // one as long as a name can be, and one that is empty
        return which == USB_STRING_NAME ? "a name that is as long as a name of the parameters can be: 63 ch" : which == USB_STRING_SERIAL ? ""
                                                                                                                                          : "obot";
    },
    .text = [](const uint8_t* data, uint32_t length) {
        REQUIRE(length <= 64);
        text_length = length;
        Bytes(data, data + length); },
    .command = [](const uint8_t* data, uint32_t length) {
        REQUIRE(length <= 64);
        command_length = length;
        Bytes(data, data + length); },
    .detach = [] {},
};

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    FuzzInput input(data, size);
    for (auto& e : Port::endpoint) e = {};
    USBDevice<Port, application> device;        // a new one for every input
    device.reset();
    // what the application has handed to send_text stays where it is until the device is done with it
    static uint8_t reply[1000];
    std::vector<uint8_t> status(64);
    uint8_t packet[1024];

    while (!input.empty()) {
        const uint8_t op = input.byte();
        const int e = op >> 4 & 3;                          // 3 is none: the device has to live with it only for 0 to 2
        switch (op & 15) {
            case 0:
            case 1: {                                       // a setup packet, as the peripheral hands it over
                auto& p = Port::endpoint[0];
                p.in.resize(8);
                input.bytes(p.in.data(), 8);
                p.tx = p.rx = State::NAK;
                device.received(0, true);
                break;
            }
            case 2:
            case 3: {                                       // a packet from the host, where the endpoint takes one
                if (e > 2 || Port::endpoint[e].rx != State::VALID) break;
                const size_t length = input.byte() % 65;
                Port::endpoint[e].in.resize(length);
                Port::endpoint[e].in.resize(input.bytes(Port::endpoint[e].in.data(), length));
                Port::endpoint[e].rx = State::NAK;
                device.received(e, false);
                break;
            }
            case 4:
            case 5:
            case 6:                                         // the host takes a packet
                if (e > 2 || Port::endpoint[e].tx != State::VALID) break;
                Port::endpoint[e].tx = State::NAK;
                device.sent(e);
                break;
            case 7:
                device.reset();
                break;
            case 8: {                                       // the application: a text reply, if the last one is done or given up
                if (device.text_busy() && !device.cancel_text()) break;
                const uint32_t length = input.word() % (sizeof(reply) + 1);
                device.send_text(reply, length);
                break;
            }
            case 9:
                device.cancel_text();
                break;
            case 10:
                device.send_status(status.data(), input.byte() % 65);
                break;
            case 11:
                (void)device.configured();
                break;
            default: {                                      // a control transfer as a host does it: setup, then its data either way
                auto& p = Port::endpoint[0];
                p.in.resize(8);
                input.bytes(p.in.data(), 8);
                const bool in = (p.in[0] & 0x80) != 0;
                uint32_t length = p.in[6] | p.in[7] << 8;
                p.tx = p.rx = State::NAK;
                device.received(0, true);
                if (in) {
                    for (int n = 0; n < 40 && p.tx == State::VALID; n++) {
                        const bool last = p.out.size() < Port::packet_size;
                        p.tx = State::NAK;
                        device.sent(0);
                        if (last) break;
                    }
                    if (p.rx == State::VALID) {             // the status
                        p.in.clear();
                        p.rx = State::NAK;
                        device.received(0, false);
                    }
                } else {
                    if (length > sizeof(packet)) length = sizeof(packet);
                    length = input.bytes(packet, length);
                    for (uint32_t at = 0; at < length && p.rx == State::VALID; at += 64) {
                        p.in.assign(packet + at, packet + (at + 64 < length ? at + 64 : length));
                        p.rx = State::NAK;
                        device.received(0, false);
                    }
                    if (p.tx == State::VALID) {
                        p.tx = State::NAK;
                        device.sent(0);
                    }
                }
                break;
            }
        }
    }
    return 0;
}
