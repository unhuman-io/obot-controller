// The USB device against a port that plays the peripheral and a host
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>
import usb.device;

static int checks, failures;
#define CHECK(condition) \
    do { \
        checks++; \
        if (!(condition)) { \
            failures++; \
            std::printf("line %d: %s\n", __LINE__, #condition); \
        } \
    } while (0)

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
    bool toggle_tx = false, toggle_rx = false;
    Bytes out, in;      // to the host, from the host
};

struct Port {
    static constexpr uint32_t packet_size = 64, packet_time_us = 60;
    static constexpr Type bulk = Type::BULK, control = Type::CONTROL;
    static inline Endpoint endpoint[3];
    static inline int address = -1;

    static void set_address(uint8_t a) { address = a; }
    static void open(int e, Type type) { endpoint[e] = Endpoint{.type = type, .tx = State::NAK, .rx = State::VALID, .out = {}, .in = {}}; }
    static void close(int e) { endpoint[e].tx = endpoint[e].rx = State::DISABLED; }
    static void tx_start(int e, const uint8_t* data, uint32_t length) {
        CHECK(endpoint[e].tx == State::NAK || (e == 0 && endpoint[e].tx == State::STALL));
        CHECK(length <= packet_size);
        endpoint[e].out.assign(data, data + length);
        endpoint[e].tx = State::VALID;
    }
    static bool tx_newest(int e, const uint8_t* data, uint32_t length) {
        if (endpoint[e].tx != State::NAK && endpoint[e].tx != State::VALID) return false;
        endpoint[e].out.assign(data, data + length);
        endpoint[e].tx = State::VALID;
        return true;
    }
    static bool tx_cancel(int e) {
        if (endpoint[e].tx != State::VALID) return true;
        endpoint[e].tx = State::NAK;
        return false;
    }
    static uint32_t rx_length(int e) { return endpoint[e].in.size(); }
    static void rx_read(int e, uint8_t* data, uint32_t length) { std::memcpy(data, endpoint[e].in.data(), length); }
    static void rx_accept(int e) { endpoint[e].rx = State::VALID; }
    static void tx_stall(int e) { endpoint[e].tx = State::STALL; }
    static void rx_stall(int e) { endpoint[e].rx = State::STALL; }
    static bool tx_open(int e) { return endpoint[e].tx == State::NAK; }
    static bool tx_stalled(int e) { return endpoint[e].tx == State::STALL; }
    static bool rx_stalled(int e) { return endpoint[e].rx == State::STALL; }
    static void tx_restart(int e) {
        endpoint[e].tx = State::NAK;
        endpoint[e].toggle_tx = false;
    }
    static void rx_restart(int e) {
        endpoint[e].rx = State::VALID;
        endpoint[e].toggle_rx = false;
    }
};

static std::string text;
static Bytes command;
static int detached;
static const char* names[] = {"", "Unhuman Inc.", "OBOT motor controller", "206c36793032",
                              "v0.6-400-g1234567-dirty Dec 17 2026 12:00:00", "a name that is as long as a name of the parameters can be: 63 ch", "ST DFU mode"};
constexpr USBApplication application = {
    .string = [](USBString which) { return names[which]; },
    .text = [](const uint8_t* data, uint32_t length) { text.assign(reinterpret_cast<const char*>(data), length); },
    .command = [](const uint8_t* data, uint32_t length) { command.assign(data, data + length); },
    .detach = [] { detached++; },
};
static USBDevice<Port, application> device;

// ---- the host's side

// An IN packet: false if the device has none (NAK) or stalls
static bool host_in(int e, Bytes& packet) {
    auto& p = Port::endpoint[e];
    if (p.tx != State::VALID) return false;
    packet = p.out;
    p.tx = State::NAK;
    p.toggle_tx = !p.toggle_tx;
    device.sent(e);
    return true;
}
static bool host_out(int e, const Bytes& packet) {
    auto& p = Port::endpoint[e];
    if (p.rx != State::VALID) return false;
    p.in = packet;
    p.rx = State::NAK;
    p.toggle_rx = !p.toggle_rx;
    device.received(e, false);
    return true;
}
static void host_setup(uint8_t type, uint8_t request, uint16_t value, uint16_t index, uint16_t length) {
    auto& p = Port::endpoint[0];
    p.in = {type, request, uint8_t(value), uint8_t(value >> 8), uint8_t(index), uint8_t(index >> 8), uint8_t(length), uint8_t(length >> 8)};
    p.tx = p.rx = State::NAK;       // as the peripheral does
    device.received(0, true);
}
// A bulk or control read: packets until a short one or until it is full
static Bytes host_read(int e, uint32_t length) {
    Bytes all, packet;
    while (all.size() < length && host_in(e, packet)) {
        all.insert(all.end(), packet.begin(), packet.end());
        if (packet.size() < 64) break;
    }
    return all;
}
static bool control_read(uint8_t type, uint8_t request, uint16_t value, uint16_t index, uint16_t length, Bytes& data) {
    host_setup(type, request, value, index, length);
    if (Port::tx_stalled(0)) return false;
    data = host_read(0, length);
    CHECK(Port::endpoint[0].tx == State::NAK);      // nothing left over
    CHECK(host_out(0, {}));
    return true;
}
static bool control_write(uint8_t type, uint8_t request, uint16_t value, uint16_t index) {
    host_setup(type, request, value, index, 0);
    if (Port::tx_stalled(0)) return false;
    Bytes packet;
    return host_in(0, packet) && packet.empty();
}
static std::string control_string(int index, uint16_t length = 255) {
    Bytes data;
    if (!control_read(0x80, 6, 0x300 | index, 0x409, length, data)) return "stall";
    CHECK(data.size() >= 2 && data[1] == 3 && (data[0] == data.size() || data.size() == length));
    std::string s;
    for (std::size_t i = 2; i < data.size(); i += 2) s += data[i];
    return s;
}

// What the obot_g474 firmware has (motorlib/peripheral/stm32g4/usb.cpp)
static const Bytes device_descriptor = {0x12, 1, 0, 2, 0xFF, 0, 0, 64, 0x93, 0x32, 0x00, 0x01, 0, 2, 1, 2, 3, 1};
static const Bytes configuration_descriptor = {
    9, 2, 64, 0, 2, 1, 4, 0xC0, 0x32,
    9, 4, 0, 0, 4, 0, 0, 0, 5,
    7, 5, 0x82, 2, 64, 0, 0, 7, 5, 2, 2, 64, 0, 0, 7, 5, 0x81, 2, 64, 0, 0x10, 7, 5, 1, 2, 64, 0, 0x10,
    9, 4, 1, 0, 0, 0xFE, 1, 1, 6, 9, 0x21, 0x0B, 0xFF, 0, 0, 8, 0x1A, 1};

int main() {
    Bytes data;
    device.reset();
    CHECK(Port::address == 0 && Port::endpoint[0].type == Type::CONTROL && !device.configured());

    // the first things a host asks, the configuration being exactly one packet long
    CHECK(control_read(0x80, 6, 0x100, 0, 64, data) && data == device_descriptor);
    host_setup(0, 5, 23, 0, 0);
    CHECK(Port::address == 0);              // the old one until the status has gone out
    CHECK(host_in(0, data) && data.empty() && Port::address == 23);
    CHECK(control_read(0x80, 6, 0x100, 0, 18, data) && data == device_descriptor);
    CHECK(control_read(0x80, 6, 0x100, 0, 8, data) && data == Bytes(device_descriptor.begin(), device_descriptor.begin() + 8));
    CHECK(control_read(0x80, 6, 0x200, 0, 9, data) && data == Bytes(configuration_descriptor.begin(), configuration_descriptor.begin() + 9));
    CHECK(configuration_descriptor.size() == 64);
    CHECK(control_read(0x80, 6, 0x200, 0, 64, data) && data == configuration_descriptor);
    CHECK(control_read(0x80, 6, 0x200, 0, 255, data) && data == configuration_descriptor);     // ends with an empty packet
    CHECK(!control_read(0x80, 6, 0x600, 0, 10, data));      // no high speed
    CHECK(control_read(0x80, 6, 0x300, 0, 255, data) && data == Bytes({4, 3, 9, 4}));
    for (int i = 1; i <= 6; i++) CHECK(control_string(i) == names[i]);
    CHECK(control_string(4, 64).size() == 31);
    CHECK(control_string(7) == "stall");
    CHECK(control_read(0x80, 8, 0, 0, 1, data) && data == Bytes{0});

    // not configured: no endpoints
    const uint8_t status[48] = {1, 2, 3};
    CHECK(!device.send_status(status, sizeof(status)));
    CHECK(!control_write(2, 1, 0, 0x81) && !control_write(1, 11, 0, 0));
    CHECK(!control_write(0, 9, 2, 0));
    CHECK(control_write(0, 9, 1, 0) && device.configured());
    CHECK(control_read(0x80, 8, 0, 0, 1, data) && data == Bytes{1});
    CHECK(control_read(0x80, 0, 0, 0, 2, data) && data == Bytes({1, 0}));

    // a stall lasts until the next request
    CHECK(!control_read(0xC0, 0x55, 0, 0, 10, data));
    CHECK(control_read(0x80, 0, 0, 0, 2, data));
    host_setup(0x00, 9, 1, 0, 5);           // data for the device: there is no such request
    CHECK(Port::tx_stalled(0) && Port::rx_stalled(0));
    // a read that the host gives up for the next request
    host_setup(0x80, 6, 0x304, 0, 255);
    CHECK(host_in(0, data) && data.size() == 64);
    CHECK(control_read(0x80, 6, 0x100, 0, 18, data) && data == device_descriptor);
    // and an address that it doesn't come back for
    host_setup(0, 5, 99, 0, 0);
    CHECK(control_read(0x80, 0, 0, 0, 2, data) && Port::address == 23);

    // commands in, the newest status out
    CHECK(host_out(2, Bytes(48, 7)) && command == Bytes(48, 7));
    CHECK(host_out(2, Bytes(48, 8)) && command == Bytes(48, 8));
    for (uint8_t n = 0; n < 5; n++) {
        const uint8_t s[48] = {n};
        CHECK(device.send_status(s, sizeof(s)));
    }
    CHECK(host_read(2, 64).at(0) == 4 && host_read(2, 64).empty());

    // text: replies of every kind of length come as one transfer
    CHECK(host_out(1, {'n', 'a', 'm', 'e'}) && text == "name");
    for (const uint32_t length : {0, 1, 63, 64, 65, 127, 128, 1000}) {
        static char reply[1000];
        for (uint32_t i = 0; i < length; i++) reply[i] = 'a' + i % 26;
        device.send_text(reply, length);
        CHECK(device.text_busy());
        CHECK(host_read(1, 1001) == Bytes(reply, reply + length));
        CHECK(!device.text_busy() && host_read(1, 64).empty());
    }
    // one that nobody reads, or only its beginning
    for (const int packets : {0, 1}) {
        device.send_text(names[5], 64);
        for (int i = 0; i < packets; i++) CHECK(host_in(1, data));
        CHECK(!device.cancel_text());
        CHECK(device.cancel_text() && !device.text_busy());
        device.send_text("new", 3);
        CHECK(host_read(1, 1000) == Bytes({'n', 'e', 'w'}));
    }
    // taken back while its packet was on the bus
    device.send_text(names[4], 64);
    CHECK(host_in(1, data));
    device.cancel_text();
    device.sent(1);
    CHECK(!device.text_busy() && Port::endpoint[1].tx == State::NAK);

    // halts
    for (const int address : {0x81, 0x82, 0x01, 0x02}) {
        const auto halted = [&] { return control_read(0x82, 0, 0, address, 2, data) && data == Bytes({1, 0}); };
        CHECK(!halted());
        CHECK(control_write(2, 3, 0, address) && halted());
        CHECK(control_write(2, 1, 0, address) && !halted());
    }
    CHECK(control_read(0x82, 0, 0, 0, 2, data) && data == Bytes({0, 0}) && control_write(2, 1, 0, 0));
    CHECK(!control_read(0x82, 0, 0, 0x83, 2, data));
    // a halted endpoint takes no status, and its data toggle starts over with the end of the halt
    host_out(2, Bytes(1, 1));
    control_write(2, 3, 0, 0x82);
    CHECK(!device.send_status(status, sizeof(status)));
    control_write(2, 1, 0, 0x82);
    CHECK(device.send_status(status, sizeof(status)) && !Port::endpoint[2].toggle_tx);

    // interfaces
    CHECK(control_write(1, 11, 0, 0) && control_write(1, 11, 0, 1) && !control_write(1, 11, 1, 0) && !control_write(1, 11, 0, 2));
    CHECK(control_read(0x81, 10, 0, 1, 1, data) && data == Bytes{0});
    CHECK(control_read(0x81, 0, 0, 0, 2, data) && data == Bytes({0, 0}));

    // into the bootloader: after the answer, and only when asked on its interface
    CHECK(control_read(0xA1, 3, 0, 1, 6, data) && data == Bytes(6, 0));
    CHECK(control_read(0xA1, 5, 0, 1, 1, data) && data == Bytes{0});
    CHECK(!control_write(0x21, 0, 1000, 0) && !control_write(0x21, 1, 0, 1) && detached == 0);
    host_setup(0x21, 0, 1000, 1, 0);
    CHECK(detached == 0 && host_in(0, data) && detached == 1);

    // a reply does not end the host's halt of its endpoint
    CHECK(control_write(2, 3, 0, 0x81) && Port::tx_stalled(1));
    device.send_text("abc", 3);
    CHECK(Port::tx_stalled(1) && !device.text_busy());
    CHECK(control_write(2, 1, 0, 0x81));
    device.send_text("abc", 3);
    CHECK(host_read(1, 64) == Bytes({'a', 'b', 'c'}) && !device.text_busy());

    // unplugged and in again, with a reply on its way
    device.send_text("abc", 3);
    device.reset();
    CHECK(!device.configured() && !device.text_busy() && Port::address == 0);
    CHECK(control_write(0, 9, 1, 0) && host_read(1, 64).empty());
    CHECK(control_write(0, 9, 0, 0) && !device.configured() && !host_out(2, Bytes(48, 1)));

    std::printf("usb: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
