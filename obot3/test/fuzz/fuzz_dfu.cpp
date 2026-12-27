// Fuzz test of the USB bootloader's device (usb/usb_dfu.cppm): a host that
// sends anything. Whatever it does, the bootloader's own flash stays as it
// is, and nothing is read or written where there is no flash.
#include <vector>
#include "fuzz.h"
import usb.dfu;

using Bytes = std::vector<uint8_t>;
enum class State { STALL,
                   NAK,
                   VALID };

struct Port {
    static constexpr uint32_t packet_size = 64;
    static constexpr int control = 0;
    static inline State tx, rx;
    static inline Bytes out, in;
    static void set_address(uint8_t a) { REQUIRE(a < 128); }
    static void open(int e, int) {
        REQUIRE(e == 0);
        tx = State::NAK;
        rx = State::VALID;
    }
    static void tx_start(int e, const uint8_t* data, uint32_t length) {
        REQUIRE(e == 0 && length <= packet_size && tx != State::VALID);
        out.assign(data, data + length);
        tx = State::VALID;
    }
    static uint32_t rx_length(int) { return in.size(); }
    static void rx_read(int, uint8_t* data, uint32_t length) {
        REQUIRE(length <= in.size());
        if (length != 0) std::memcpy(data, in.data(), length);
    }
    static void rx_accept(int) { rx = State::VALID; }
    static void rx_stall(int) { rx = State::STALL; }
    static void tx_stall(int) { tx = State::STALL; }
};

// A small flash, so that all of it is within reach of the fuzzer: 8K of bootloader and 24K of application
struct Flash {
    static constexpr uint32_t word_size = 8, page = 2048, size = 32 * 1024, rom_size = 4096;
    static inline uint8_t memory[size], system[rom_size];
    static inline bool programmed[size / 8];
    static uint32_t base() { return 0x08000000; }
    static uint32_t end() { return base() + size; }
    static uint32_t application_address() { return 0x08002000; }
    static uint32_t page_size() { return page; }
    static uint32_t rom() { return 0x1FFF0000; }
    static uint32_t rom_end() { return rom() + rom_size; }
    static const uint8_t* at(uint32_t a) {
        REQUIRE((a >= base() && a <= end()) || (a >= rom() && a <= rom_end()));
        return a >= rom() ? system + (a - rom()) : memory + (a - base());
    }
    static uint32_t erase_page(uint32_t a) {
        REQUIRE(a % page == 0 && a >= application_address() && a < end());
        std::memset(memory + (a - base()), 0xFF, page);
        std::memset(programmed + (a - base()) / 8, 0, page / 8);
        return 0;
    }
    static uint32_t program(uint32_t a, const uint8_t* bytes) {
        REQUIRE(a % 8 == 0 && a >= application_address() && a + 8 <= end());
        if (programmed[(a - base()) / 8]) return 1;         // the flash takes a double word once
        programmed[(a - base()) / 8] = true;
        std::memcpy(memory + (a - base()), bytes, 8);
        return 0;
    }
    static void kick() {}
};

constexpr DFUStrings strings = {"Unhuman Inc.", "obot3 bootloader", "206c36793032", "v0.6"};

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    FuzzInput input(data, size);
    std::memset(Flash::memory, 0xFF, sizeof(Flash::memory));
    std::memset(Flash::memory, 0xB0, 0x2000);
    std::memset(Flash::system, 0x55, sizeof(Flash::system));
    std::memset(Flash::programmed, 0, sizeof(Flash::programmed));
    Port::in.clear();
    Port::out.clear();
    DFUDevice<Port, Flash> device(strings);     // a new one for every input
    device.reset();
    uint8_t packet[4096];

    while (!input.empty()) {
        const uint8_t op = input.byte();
        switch (op & 7) {
            case 0: {                                       // a setup packet alone
                Port::in.resize(8);
                input.bytes(Port::in.data(), 8);
                Port::tx = Port::rx = State::NAK;
                device.received(0, true);
                break;
            }
            case 1: {                                       // a packet from the host
                if (Port::rx != State::VALID) break;
                const size_t length = input.byte() % 65;
                Port::in.resize(length);
                Port::in.resize(input.bytes(Port::in.data(), length));
                Port::rx = State::NAK;
                device.received(0, false);
                break;
            }
            case 2:                                         // the host takes a packet
                if (Port::tx != State::VALID) break;
                Port::tx = State::NAK;
                device.sent(0);
                break;
            case 3:
                device.reset();
                break;
            case 4:
                device.work();
                break;
            default: {                                      // a whole control transfer, mostly a dfu request to the interface
                Port::in.resize(8);
                input.bytes(Port::in.data(), 8);
                if (op & 8) {
                    const bool to_host = (op & 16) != 0;
                    Port::in[0] = to_host ? 0xA1 : 0x21;
                    Port::in[1] %= 8;
                    Port::in[4] = Port::in[5] = 0;
                    if (op & 32) Port::in[2] = Port::in[3] = 0;     // block 0: a command
                    else if (op & 64) Port::in[2] = 2 + Port::in[2] % 16, Port::in[3] = 0;
                }
                const bool in = (Port::in[0] & 0x80) != 0;
                uint32_t length = Port::in[6] | Port::in[7] << 8;
                Port::tx = Port::rx = State::NAK;
                device.received(0, true);
                device.work();
                if (in) {
                    for (int n = 0; n < 80 && Port::tx == State::VALID; n++) {
                        const bool last = Port::out.size() < Port::packet_size;
                        Port::tx = State::NAK;
                        device.sent(0);
                        if (last) break;
                    }
                    if (Port::rx == State::VALID) {
                        Port::in.clear();
                        Port::rx = State::NAK;
                        device.received(0, false);
                    }
                } else {
                    if (length > sizeof(packet)) length = sizeof(packet);
                    length = input.bytes(packet, length);
                    for (uint32_t at = 0; at < length && Port::rx == State::VALID; at += 64) {
                        Port::in.assign(packet + at, packet + (at + 64 < length ? at + 64 : length));
                        Port::rx = State::NAK;
                        device.received(0, false);
                    }
                    if (Port::tx == State::VALID) {
                        Port::tx = State::NAK;
                        device.sent(0);
                    }
                }
                for (int n = 0; n < 4; n++) device.work();
                break;
            }
        }
        // the bootloader itself: never touched
        for (uint32_t i = 0; i < 0x2000; i += 257) REQUIRE(Flash::memory[i] == 0xB0);
    }
    for (uint32_t i = 0; i < 0x2000; i++) REQUIRE(Flash::memory[i] == 0xB0);
    return 0;
}
