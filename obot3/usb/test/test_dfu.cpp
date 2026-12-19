// The DFU device against a host that does what dfu-util does (dfuse.c), request by request
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>
import usb.dfu;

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
enum class State { STALL,
                   NAK,
                   VALID };

struct Port {
    static constexpr uint32_t packet_size = 64;
    static constexpr int control = 0;
    static inline State tx, rx;
    static inline Bytes out, in;
    static inline int address = -1;
    static void set_address(uint8_t a) { address = a; }
    static void open(int, int) {
        tx = State::NAK;
        rx = State::VALID;
    }
    static void tx_start(int, const uint8_t* data, uint32_t length) {
        CHECK(length <= packet_size && tx != State::VALID);
        out.assign(data, data + length);
        tx = State::VALID;
    }
    static uint32_t rx_length(int) { return in.size(); }
    static void rx_read(int, uint8_t* data, uint32_t length) { std::memcpy(data, in.data(), length); }
    static void rx_accept(int) { rx = State::VALID; }
    static void rx_stall(int) { rx = State::STALL; }
    static void tx_stall(int) { tx = State::STALL; }
};

struct Flash {
    static constexpr uint32_t word_size = 8, page = 2048, size = 512 * 1024;
    static inline uint8_t memory[size], system[28 * 1024];
    static inline bool programmed[size / 8];        // since its erase: takes nothing more, whatever it reads as
    static inline int erases, programs;
    static inline uint32_t fail_erase, fail_program, fail_bit;
    static uint32_t base() { return 0x08000000; }
    static uint32_t end() { return base() + size; }
    static uint32_t application_address() { return 0x08002000; }
    static uint32_t page_size() { return page; }
    static uint32_t rom() { return 0x1FFF0000; }
    static uint32_t rom_end() { return 0x1FFF7000; }
    static const uint8_t* at(uint32_t a) { return a >= rom() ? system + (a - rom()) : memory + (a - base()); }
    static uint32_t erase_page(uint32_t a) {
        CHECK(a % page == 0 && a >= application_address() && a < end());
        if (a == fail_erase) return 1;
        std::memset(memory + (a - base()), 0xFF, page);
        std::fill_n(programmed + (a - base()) / 8, page / 8, false);
        erases++;
        return 0;
    }
    static uint32_t program(uint32_t a, const uint8_t* bytes) {
        CHECK(a % 8 == 0 && a >= application_address() && a + 8 <= end());
        if (a == fail_program) return 1;
        if (programmed[(a - base()) / 8]) return 1;
        programmed[(a - base()) / 8] = true;
        std::memcpy(memory + (a - base()), bytes, 8);
        if (a == fail_bit) memory[a - base()] ^= 1;
        programs++;
        return 0;
    }
    static void kick() {}
};

constexpr DFUStrings strings = {"Unhuman Inc.", "obot3 bootloader", "206c36793032", "v0.6"};
static DFUDevice<Port, Flash> device(strings);

// ---- the host

static bool in_packet(Bytes& packet) {
    if (Port::tx != State::VALID) return false;
    packet = Port::out;
    Port::tx = State::NAK;
    device.sent(0);
    return true;
}
static void out_packet(const Bytes& packet) {
    CHECK(Port::rx == State::VALID);
    Port::in = packet;
    Port::rx = State::NAK;
    device.received(0, false);
}
static void setup(uint8_t type, uint8_t request, uint16_t value, uint16_t index, uint16_t length) {
    Port::in = {type, request, uint8_t(value), uint8_t(value >> 8), uint8_t(index), uint8_t(index >> 8), uint8_t(length), uint8_t(length >> 8)};
    Port::tx = Port::rx = State::NAK;
    device.received(0, true);
}
// The loop of the bootloader runs in between
static bool read(uint8_t type, uint8_t request, uint16_t value, uint16_t length, Bytes& data) {
    setup(type, request, value, type & 1 ? dfu_interface : 0, length);
    device.work();
    if (Port::tx == State::STALL) return false;
    data.clear();
    Bytes packet;
    while (data.size() < length && in_packet(packet)) {
        data.insert(data.end(), packet.begin(), packet.end());
        if (packet.size() < 64) break;
    }
    out_packet({});
    device.work();
    return true;
}
static bool write(uint8_t type, uint8_t request, uint16_t value, const Bytes& data) {
    setup(type, request, value, type & 1 ? dfu_interface : 0, data.size());
    device.work();
    for (std::size_t at = 0; at < data.size(); at += 64) {
        if (Port::rx == State::STALL) return false;         // this is what a packet to the device meets
        out_packet(Bytes(data.begin() + at, data.begin() + std::min(at + 64, data.size())));
    }
    if (Port::tx == State::STALL) return false;
    Bytes packet;
    CHECK(in_packet(packet) && packet.empty());
    device.work();
    return true;
}
struct Status {
    int status, timeout, state;
};
static Status get_status() {
    Bytes b;
    CHECK(read(0xA1, 3, 0, 6, b) && b.size() == 6);
    return {b[0], b[1] | b[2] << 8 | b[3] << 16, b[4]};
}
static bool dnload(uint16_t block, const Bytes& data) { return write(0x21, 1, block, data); }

// dfuse_special_command(): false where dfu-util gives up
static bool command(uint8_t code, uint32_t address) {
    if (!dnload(0, {code, uint8_t(address), uint8_t(address >> 8), uint8_t(address >> 16), uint8_t(address >> 24)})) return false;
    Status s = get_status();
    if (s.state != 4) return false;
    CHECK(s.timeout == 0);
    s = get_status();
    if (s.status != 0) return false;
    if (!write(0x21, 6, 0, {})) return false;
    s = get_status();
    CHECK(s.timeout == 0);
    return s.state == 2;
}
// dfuse_dnload_chunk()
static bool chunk(const Bytes& data) {
    if (!dnload(2, data)) return false;
    Status s;
    int asked = 0;
    do {
        s = get_status();
        CHECK(s.timeout == 0 && ++asked < 5);
    } while (s.state != 5 && s.state != 10 && s.state != 7 && asked < 5);
    return s.status == 0;
}
static bool download(uint32_t address, const Bytes& data) {
    for (std::size_t p = 0; p < data.size(); p += 2048) {
        if (!command(0x41, address + p) || !command(0x21, address + p)) return false;
        if (!chunk(Bytes(data.begin() + p, data.begin() + std::min(p + 2048, data.size())))) return false;
    }
    return true;
}
static Bytes upload(uint32_t address, uint32_t length) {
    Bytes all, part;
    CHECK(command(0x21, address));
    for (uint16_t block = 2; all.size() < length; block++) {
        const uint16_t size = std::min<uint32_t>(2048, length - all.size());
        if (!read(0xA1, 2, block, size, part)) break;
        all.insert(all.end(), part.begin(), part.end());
        if (part.size() < size) break;
    }
    write(0x21, 6, 0, {});
    return all;
}
static std::string text(int index) {
    Bytes b;
    if (!read(0x80, 6, 0x300 | index, 255, b)) return "stall";
    CHECK(b[0] == b.size() && b[1] == 3);
    std::string s;
    for (std::size_t i = 2; i < b.size(); i += 2) s += b[i];
    return s;
}

int main() {
    for (uint32_t i = 0; i < Flash::size; i++) Flash::memory[i] = i * 7 + 3;
    std::fill_n(Flash::programmed, Flash::size / 8, true);
    for (uint32_t i = 0; i < sizeof(Flash::system); i++) Flash::system[i] = i * 5;
    Bytes b;

    device.reset();
    CHECK(!read(0xA1, 3, 0, 6, b));                     // not configured yet
    CHECK(read(0x80, 6, 0x100, 18, b) && b.size() == 18 && b[8] == 0x93 && b[9] == 0x32);
    CHECK((b[10] | b[11] << 8) != 0x0100);               // the motors': the usb_rt kernel driver would crash on it
    CHECK(write(0, 5, 17, {}) && Port::address == 17);
    CHECK(read(0x80, 6, 0x200, 255, b) && b.size() == 27 && b[2] == 27 && b[18] == 9 && b[19] == 0x21 && b[23] == 0 && b[24] == 8);
    CHECK(text(0) == "\x09" || text(0).size() == 1);
    CHECK(text(3) == "206c36793032" && text(6) == "stall");
    CHECK(text(5) == "@Internal Flash /0x08000000/004*002Ka,252*002Kg/0x1FFF0000/001*028Ka");
    CHECK(write(0, 9, 1, {}) && device.configured() && write(1, 11, 0, {}));
    CHECK(get_status().state == 2);

    // an application of every kind of length, and nothing next to it touched
    for (const uint32_t length : {1u, 64u, 2047u, 2048u, 2049u, 50001u}) {
        Bytes image(length);
        for (uint32_t i = 0; i < length; i++) image[i] = i * 13 + length;
        const uint8_t before = Flash::memory[0x1FFF], behind = Flash::memory[0x2000 + (length + 2047) / 2048 * 2048];
        CHECK(download(0x08002000, image));
        CHECK(std::memcmp(Flash::memory + 0x2000, image.data(), length) == 0);
        CHECK(Flash::memory[0x1FFF] == before && Flash::memory[0x2000 + (length + 2047) / 2048 * 2048] == behind);
        CHECK(upload(0x08002000, length) == image);
        CHECK(get_status().state == 2);
    }
    // erased already: no need to
    CHECK(command(0x41, 0x08004000));
    const int erases = Flash::erases;
    CHECK(command(0x41, 0x08004000) && command(0x41, 0x08004123) && Flash::erases == erases);

    // an image with a page and more of 0xFF in it: the next one can still be loaded there
    {
        Bytes gap(3 * 2048 + 100, 0xFF), full(gap.size(), 0x5A);
        for (int i = 0; i < 100; i++) gap[i] = gap[gap.size() - 1 - i] = i;
        for (const Bytes& image : {gap, full, gap, gap}) {
            CHECK(download(0x08010000, image));
            CHECK(std::memcmp(Flash::memory + 0x10000, image.data(), image.size()) == 0);
        }
        // and 0xFF does not go over something else unseen
        CHECK(command(0x41, 0x08010000) && command(0x21, 0x08010000) && chunk(Bytes(64, 0x5A)));
        CHECK(command(0x21, 0x08010000) && !chunk(Bytes(64, 0xFF)));
        CHECK(get_status().status == 7 && write(0x21, 4, 0, {}));
    }
    // endpoint 0 is an endpoint too
    CHECK(read(0x82, 0, 0, 2, b) && b == Bytes({0, 0}) && write(2, 1, 0, {}) && !write(2, 3, 0, {}));
    // more data than the request said, or less
    for (const int size : {11, 9}) {
        setup(0x21, 1, 2, dfu_interface, 10);
        out_packet(Bytes(size));
        CHECK(Port::tx == State::STALL && Port::rx == State::STALL);
        CHECK(get_status().state == 2);
    }
    // a host that configures it anew starts over
    CHECK(!dnload(1, {1}) && get_status().state == 10 && write(0, 9, 1, {}) && get_status().state == 2);

    // the bootloader itself, and what is no flash
    const auto error = [](int status) {
        const Status s = get_status();
        const bool ok = s.state == 10 && s.status == status;
        CHECK(!dnload(2, {1, 2, 3}));                   // nothing goes on before it is cleared
        CHECK(get_status().state == 10);
        CHECK(write(0x21, 4, 0, {}) && get_status().state == 2);
        return ok;
    };
    for (const uint32_t address : {0x08000000u, 0x08001FFFu, 0x08080000u, 0x1FFF0000u, 0u}) CHECK(!command(0x41, address) && error(8));
    for (const uint32_t address : {0x07FFFFFFu, 0x08080000u, 0x1FFF7000u, 0x20000000u}) CHECK(!command(0x21, address) && error(8));
    CHECK(command(0x21, 0x08000000) && !chunk(Bytes(16)) && error(8));
    CHECK(command(0x21, 0x0807FFF8) && !chunk(Bytes(16)) && error(8));
    CHECK(command(0x21, 0x08002004) && !chunk(Bytes(16)) && error(8));
    // an erase of everything, and what there is no command for
    CHECK(dnload(0, {0x41}) && get_status().state == 4 && error(1));
    CHECK(dnload(0, {0x92}) && get_status().state == 4 && error(1));
    CHECK(!dnload(1, {1}) && error(15));
    CHECK(!dnload(2, Bytes(2049)) && error(15));

    // a flash that fails
    Flash::fail_erase = 0x08006000;
    CHECK(!command(0x41, 0x08006000) && error(4));
    Flash::fail_program = 0x08004010;
    CHECK(command(0x41, 0x08004000) && command(0x21, 0x08004000) && !chunk(Bytes(64)) && error(3));
    Flash::fail_program = 0;
    Flash::fail_bit = 0x08004010;
    CHECK(command(0x41, 0x08004000) && command(0x21, 0x08004000) && !chunk(Bytes(64)) && error(7));
    Flash::fail_bit = 0;

    // reads: to the end of the flash, and the system memory
    CHECK(upload(0x0807F000, 8192).size() == 4096);
    CHECK(upload(0x08000000, 8) == Bytes(Flash::memory, Flash::memory + 8));
    CHECK(upload(0x1FFF0000, 8) == Bytes(Flash::system, Flash::system + 8));
    CHECK(read(0xA1, 2, 0, 64, b) && b == Bytes({0x00, 0x21, 0x41}));

    // a host that gives up in the middle of the data, and starts over
    setup(0x21, 1, 2, dfu_interface, 2048);
    out_packet(Bytes(64));
    CHECK(get_status().state == 2 && command(0x21, 0x08002000));

    // the way out: not before its status has been read
    CHECK(command(0x21, 0x1FFF0000) && read(0xA1, 2, 2, 8, b) && b.size() == 8 && get_status().state == 9);
    CHECK(!device.leaving() && dnload(2, {}) && !device.leaving());
    CHECK(get_status().state == 7 && device.leaving() && device.leave_address() == 0x1FFF0000);

    std::printf("dfu: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
