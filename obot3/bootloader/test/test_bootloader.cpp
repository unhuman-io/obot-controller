// The parts of the bootloaders that are the same on every processor, on the
// PC: the loader against a flash that is an array, the serial framing, and a
// request that goes through two applications to a bootloader behind them.
//   ./run.sh
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include "../bootloader_load.h"
#include "../bootloader_relay.h"
#include "../bootloader_serial.h"
#include "test_flash.h"

static int failures;
#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            std::printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition); \
            failures++; \
        } \
    } while (0)

template <typename Flash>
static BootloaderReply ask(uint8_t command, uint32_t address = 0, uint8_t length = 0, const void* data = nullptr, std::size_t data_size = 0,
                           uint8_t route = 0, bool* reset = nullptr) {
    BootloaderRequest request{};
    request.command = command;
    request.length = length;
    request.route = route;
    request.address = address;
    if (data != nullptr) std::memcpy(request.data, data, data_size);
    BootloaderReply reply{};
    const bool r = bootloader_load<Flash>(request, reply);
    if (reset != nullptr) *reset = r;
    return reply;
}

template <typename Flash>
static void test_load() {
    Flash::reset();
    const uint32_t app = Flash::application_address();

    BootloaderReply reply = ask<Flash>(BOOTLOADER_INFO);
    BootloaderInfo info;
    CHECK(reply.status == BOOTLOADER_OK && reply.value == BOOTLOADER_PROTOCOL_VERSION && reply.length == sizeof(info));
    std::memcpy(&info, reply.data, sizeof(info));
    CHECK(info.application_address == app && info.flash_end == Flash::end() && info.page_size == Flash::page_size());
    CHECK(info.write_size == Flash::word_size && info.max_data % Flash::word_size == 0 && info.max_data > 0 && info.max_data <= 56);

    // an image of 20000 bytes, as a host loads it: erase, write in steps of max_data, crc
    std::vector<uint8_t> image(20000);
    for (std::size_t k = 0; k < image.size(); k++) image[k] = static_cast<uint8_t>(k * 7 + (k >> 8));
    uint32_t length = static_cast<uint32_t>(image.size());
    reply = ask<Flash>(BOOTLOADER_ERASE, app, 0, &length, 4);
    CHECK(reply.status == BOOTLOADER_OK && Flash::erases == 0 && Flash::kicks == 3);      // blank pages are not erased
    for (uint32_t offset = 0; offset < length; offset += info.max_data) {
        const uint8_t n = static_cast<uint8_t>(length - offset < info.max_data ? length - offset : info.max_data);
        reply = ask<Flash>(BOOTLOADER_WRITE, app + offset, n, image.data() + offset, n);
        CHECK(reply.status == BOOTLOADER_OK);
    }
    CHECK(std::memcmp(Flash::at(app), image.data(), length) == 0);
    CHECK(*Flash::at(app + length) == 0xFF || length % Flash::word_size == 0);        // filled up with 0xFF
    CHECK(*Flash::at(app - 1) == 0xB0);
    reply = ask<Flash>(BOOTLOADER_CRC, app, 0, &length, 4);
    // zlib.crc32 of that image, from python: bytes((k * 7 + (k >> 8)) & 255 for k in range(20000))
    CHECK(reply.status == BOOTLOADER_OK && reply.value == 0xCA2CD333);
    CHECK(bootloader_crc32(reinterpret_cast<const uint8_t*>("123456789"), 9) == 0xCBF43926);

    // a WRITE again (its reply was lost): nothing is programmed, no error
    const int programs = Flash::programs;
    reply = ask<Flash>(BOOTLOADER_WRITE, app, static_cast<uint8_t>(info.max_data), image.data(), info.max_data);
    CHECK(reply.status == BOOTLOADER_OK && Flash::programs == programs);
    // other data where there is some already: the flash's error, with its flags
    uint8_t other[16] = {1, 2, 3};
    reply = ask<Flash>(BOOTLOADER_WRITE, app, 16, other, 16);
    CHECK(reply.status == BOOTLOADER_FLASH_ERROR && reply.value == 0x20);
    // erased first, it goes; the erase is of whole pages and only of those in the range
    uint32_t one = 1;
    reply = ask<Flash>(BOOTLOADER_ERASE, app + Flash::page_size() + 5, 0, &one, 4);
    CHECK(reply.status == BOOTLOADER_OK && Flash::erases == 1);
    CHECK(std::memcmp(Flash::at(app), image.data(), Flash::page_size()) == 0 && *Flash::at(app + Flash::page_size()) == 0xFF &&
          *Flash::at(app + 2 * Flash::page_size() - 1) == 0xFF && *Flash::at(app + 2 * Flash::page_size()) == image[2 * Flash::page_size()]);
    reply = ask<Flash>(BOOTLOADER_WRITE, app + Flash::page_size(), 16, other, 16);
    CHECK(reply.status == BOOTLOADER_OK);
    reply = ask<Flash>(BOOTLOADER_READ, app + Flash::page_size(), 16);
    CHECK(reply.status == BOOTLOADER_OK && reply.length == 16 && std::memcmp(reply.data, other, 16) == 0);
    // flash that does not take what is written
    Flash::fail_at = app + Flash::page_size() + 64;
    reply = ask<Flash>(BOOTLOADER_WRITE, app + Flash::page_size() + 64, 16, other, 16);
    CHECK(reply.status == BOOTLOADER_VERIFY_ERROR);

    // what is refused: the bootloader's own pages, past the end, an address that is not a word's, too much data
    reply = ask<Flash>(BOOTLOADER_WRITE, app - Flash::word_size, 8, other, 8);
    CHECK(reply.status == BOOTLOADER_BAD_RANGE);
    reply = ask<Flash>(BOOTLOADER_WRITE, Flash::end() - 16, 32, other, 16);
    CHECK(reply.status == BOOTLOADER_BAD_RANGE);
    reply = ask<Flash>(BOOTLOADER_WRITE, app + 4 * Flash::page_size() + 4, 8, other, 8);
    CHECK(reply.status == BOOTLOADER_BAD_RANGE);
    reply = ask<Flash>(BOOTLOADER_WRITE, app + 4 * Flash::page_size(), static_cast<uint8_t>(info.max_data + 1), other, 8);
    CHECK(reply.status == BOOTLOADER_BAD_RANGE);
    uint32_t huge = 0xFFFFFFF0;
    reply = ask<Flash>(BOOTLOADER_ERASE, app, 0, &huge, 4);
    CHECK(reply.status == BOOTLOADER_BAD_RANGE);
    reply = ask<Flash>(BOOTLOADER_ERASE, Flash::base(), 0, &one, 4);
    CHECK(reply.status == BOOTLOADER_BAD_RANGE && *Flash::at(Flash::base()) == 0xB0);
    reply = ask<Flash>(BOOTLOADER_CRC, Flash::base(), 0, &huge, 4);
    CHECK(reply.status == BOOTLOADER_BAD_RANGE);
    reply = ask<Flash>(BOOTLOADER_READ, Flash::end() - 8, 16);
    CHECK(reply.status == BOOTLOADER_BAD_RANGE);
    reply = ask<Flash>(BOOTLOADER_READ, Flash::base(), 56);       // reading the bootloader is allowed
    CHECK(reply.status == BOOTLOADER_OK && reply.data[55] == 0xB0);
    reply = ask<Flash>(0x17);
    CHECK(reply.status == BOOTLOADER_BAD_COMMAND);
    reply = ask<Flash>(0x01);      // the earlier bootloader's write
    CHECK(reply.status == BOOTLOADER_BAD_COMMAND);

    // a request for a node behind this one: nothing is done with it
    const int erases = Flash::erases;
    uint32_t all = Flash::end() - app;
    reply = ask<Flash>(BOOTLOADER_ERASE, app, 0, &all, 4, 1);
    CHECK(reply.status == BOOTLOADER_NO_ROUTE && Flash::erases == erases);
    bool reset = false;
    reply = ask<Flash>(BOOTLOADER_RESET, 0, 0, nullptr, 0, 1, &reset);
    CHECK(reply.status == BOOTLOADER_NO_ROUTE && !reset);
    reply = ask<Flash>(BOOTLOADER_RESET, 0, 0, nullptr, 0, 0, &reset);
    CHECK(reply.status == BOOTLOADER_OK && reset);
    reply = ask<Flash>(BOOTLOADER_ENTER, 0, 0, nullptr, 0, 0, &reset);
    CHECK(reply.status == BOOTLOADER_OK && !reset);
}

static void test_serial() {
    BootloaderRequest request{};
    request.command = BOOTLOADER_WRITE;
    request.sequence = 7;
    request.length = 48;
    request.address = 0x08004000;
    for (int k = 0; k < 48; k++) request.data[k] = static_cast<uint8_t>(0xA5 - k);     // start bytes in the data
    const std::size_t size = bootloader_request_size(request.command, request.length);
    CHECK(size == 56 && bootloader_request_size(BOOTLOADER_INFO, 0) == 8 && bootloader_request_size(BOOTLOADER_CRC, 0) == 12 &&
          bootloader_request_size(BOOTLOADER_WRITE, 200) == 64 && bootloader_reply_size(20) == 28);
    uint8_t frame[bootloader_serial_max];
    const std::size_t n = bootloader_serial_frame(BOOTLOADER_SERIAL_REQUEST, reinterpret_cast<const uint8_t*>(&request), size, frame);
    CHECK(n == size + 5 && frame[0] == 0xA5 && frame[1] == 0x10 && frame[2] == size);
    CHECK(bootloader_crc16(reinterpret_cast<const uint8_t*>("123456789"), 9) == 0x29B1);

    BootloaderSerialReceiver receiver;
    int got = 0;
    // noise, half a frame, then the frame twice
    const uint8_t noise[] = {0x00, 0xFF, 0xA5, 0x10, 0x90, 0x12, 0xA5, 0x10, 0x08, 1, 2, 3};
    for (uint8_t byte : noise) got += receiver.put(byte);
    CHECK(got == 0);
    // (the half frame above waits for 8 bytes and a check: it swallows the start of what follows, which is then lost,
    // and the one after that is taken: a host repeats its request)
    for (int repeat = 0; repeat < 3; repeat++) {
        for (std::size_t k = 0; k < n; k++) {
            if (receiver.put(frame[k])) {
                got++;
                BootloaderRequest back;
                CHECK(receiver.kind() == BOOTLOADER_SERIAL_REQUEST && receiver.length() == size);
                CHECK(bootloader_request_from(receiver.payload(), receiver.length(), back) && std::memcmp(&back, &request, sizeof(back)) == 0);
            }
        }
    }
    CHECK(got == 2);
    // one wrong bit: nothing
    frame[20] ^= 0x10;
    got = 0;
    for (std::size_t k = 0; k < n; k++) got += receiver.put(frame[k]);
    CHECK(got == 0);
    // a short request: the bytes that were not sent are 0
    request = BootloaderRequest{};
    request.command = BOOTLOADER_INFO;
    request.sequence = 9;
    const std::size_t m = bootloader_serial_frame(BOOTLOADER_SERIAL_REQUEST, reinterpret_cast<const uint8_t*>(&request), 8, frame);
    CHECK(m == 13);
    got = 0;
    for (std::size_t k = 0; k < m; k++) got += receiver.put(frame[k]);
    BootloaderRequest back;
    std::memset(&back, 0x55, sizeof(back));
    CHECK(got == 1 && bootloader_request_from(receiver.payload(), receiver.length(), back) && back.command == BOOTLOADER_INFO && back.sequence == 9 &&
          back.data[55] == 0);
    CHECK(!bootloader_request_from(frame, 7, back));
}

// Three nodes in a row, as on the power board: the host speaks to the first
// (bytes of a can frame), which has the second behind it on a UART, which has
// the third behind it on one wire. The first two run applications, the third
// is in its bootloader or runs an application too.
using Bytes = std::vector<uint8_t>;
struct Remote {
    bool in_bootloader = false;
    BootloaderSerialReceiver receiver;
    // bytes from the wire in, bytes to the wire out
    Bytes wire(const Bytes& in) {
        Bytes out;
        for (uint8_t byte : in) {
            if (!receiver.put(byte) || receiver.kind() != BOOTLOADER_SERIAL_REQUEST) continue;
            BootloaderReply reply{};
            if (in_bootloader) {
                BootloaderRequest request;
                if (!bootloader_request_from(receiver.payload(), receiver.length(), request)) continue;
                reply.command = request.command | BOOTLOADER_REPLY;
                reply.sequence = request.sequence;
                if (bootloader_load<TestFlash<16, 1>>(request, reply)) in_bootloader = false;       // RESET: into the application
            } else {
                uint8_t bytes[sizeof(BootloaderRequest)];
                std::memcpy(bytes, receiver.payload(), receiver.length());
                bool enter;
                if (bootloader_application(bytes, receiver.length(), true, reply, enter) != BootloaderFor::HERE) continue;
                if (enter) in_bootloader = true;
            }
            uint8_t frame[bootloader_serial_max];
            const std::size_t n = bootloader_serial_frame(BOOTLOADER_SERIAL_REPLY, reinterpret_cast<const uint8_t*>(&reply), bootloader_reply_size(reply.length), frame);
            out.insert(out.end(), frame, frame + n);
        }
        return out;
    }
};
// an application with a node behind it on a serial port: what it gets from above as a frame's bytes, what it
// sends up as the same
template <typename Behind>
struct Relay {
    Behind behind;
    BootloaderSerialReceiver from_behind;
    bool entered = false;
    Bytes request(Bytes bytes) {
        BootloaderReply reply{};
        bool enter;
        switch (bootloader_application(bytes.data(), bytes.size(), false, reply, enter)) {
            case BootloaderFor::NOBODY:
                return {};
            case BootloaderFor::HERE: {
                const uint8_t* p = reinterpret_cast<const uint8_t*>(&reply);
                return Bytes(p, p + bootloader_reply_size(reply.length));
            }
            case BootloaderFor::BEHIND:
                break;
        }
        uint8_t frame[bootloader_serial_max];
        const std::size_t n = bootloader_serial_frame(BOOTLOADER_SERIAL_REQUEST, bytes.data(), bytes.size(), frame);
        Bytes up;
        for (uint8_t byte : behind.wire(Bytes(frame, frame + n))) {
            if (from_behind.put(byte) && from_behind.kind() == BOOTLOADER_SERIAL_REPLY) {
                up.assign(from_behind.payload(), from_behind.payload() + from_behind.length());
            }
        }
        return up;
    }
    // the same node seen from a serial port above it
    BootloaderSerialReceiver from_above;
    Bytes wire(const Bytes& in) {
        Bytes out;
        for (uint8_t byte : in) {
            if (!from_above.put(byte) || from_above.kind() != BOOTLOADER_SERIAL_REQUEST) continue;
            const Bytes up = request(Bytes(from_above.payload(), from_above.payload() + from_above.length()));
            if (up.empty()) continue;
            uint8_t frame[bootloader_serial_max];
            const std::size_t n = bootloader_serial_frame(BOOTLOADER_SERIAL_REPLY, up.data(), up.size(), frame);
            out.insert(out.end(), frame, frame + n);
        }
        return out;
    }
};

static void test_relay() {
    using Flash = TestFlash<16, 1>;
    Flash::reset();
    Relay<Relay<Remote>> main_controller;
    Remote& remote = main_controller.behind.behind;
    uint8_t sequence = 0;
    auto host = [&](uint8_t route, uint8_t command, uint32_t address = 0, uint8_t length = 0, const void* data = nullptr, std::size_t data_size = 0) {
        BootloaderRequest request{};
        request.command = command;
        request.sequence = ++sequence;
        request.length = length;
        request.route = route;
        request.address = address;
        if (data != nullptr) std::memcpy(request.data, data, data_size);
        const uint8_t* p = reinterpret_cast<const uint8_t*>(&request);
        const Bytes up = main_controller.request(Bytes(p, p + BOOTLOADER_HEADER_SIZE + data_size));
        BootloaderReply reply{};
        reply.status = 0xFF;        // no reply
        if (up.size() >= BOOTLOADER_HEADER_SIZE) std::memcpy(&reply, up.data(), up.size());
        if (reply.status != 0xFF) CHECK(reply.command == (command | BOOTLOADER_REPLY) && reply.sequence == sequence);
        return reply;
    };

    // each of the three says that it runs its application
    for (uint8_t route = 0; route < 3; route++) {
        const BootloaderReply reply = host(route, BOOTLOADER_INFO);
        CHECK(reply.status == BOOTLOADER_APPLICATION && reply.value == BOOTLOADER_PROTOCOL_VERSION);
    }
    CHECK(host(3, BOOTLOADER_INFO).status == 0xFF);      // nothing behind the third: no reply
    // nothing is written by an application
    uint8_t data[16] = {1, 2, 3, 4};
    CHECK(host(2, BOOTLOADER_WRITE, Flash::application_address(), 16, data, 16).status == BOOTLOADER_APPLICATION);
    CHECK(*Flash::at(Flash::application_address()) == 0xFF);
    // the first two have no bootloader to go to; the third has
    CHECK(host(0, BOOTLOADER_ENTER).status == BOOTLOADER_BAD_COMMAND);
    CHECK(host(1, BOOTLOADER_ENTER).status == BOOTLOADER_BAD_COMMAND);
    CHECK(host(2, BOOTLOADER_ENTER).status == BOOTLOADER_OK && remote.in_bootloader);
    // and is loaded through the other two
    BootloaderReply reply = host(2, BOOTLOADER_INFO);
    BootloaderInfo info;
    std::memcpy(&info, reply.data, sizeof(info));
    CHECK(reply.status == BOOTLOADER_OK && reply.length == sizeof(info) && info.write_size == 16 && info.max_data == 48);
    std::vector<uint8_t> image(1000);
    for (std::size_t k = 0; k < image.size(); k++) image[k] = static_cast<uint8_t>(k ^ 0xA5);
    uint32_t length = static_cast<uint32_t>(image.size());
    CHECK(host(2, BOOTLOADER_ERASE, info.application_address, 0, &length, 4).status == BOOTLOADER_OK);
    for (uint32_t offset = 0; offset < length; offset += info.max_data) {
        const uint8_t n = static_cast<uint8_t>(length - offset < info.max_data ? length - offset : info.max_data);
        CHECK(host(2, BOOTLOADER_WRITE, info.application_address + offset, n, image.data() + offset, n).status == BOOTLOADER_OK);
    }
    reply = host(2, BOOTLOADER_CRC, info.application_address, 0, &length, 4);
    CHECK(reply.status == BOOTLOADER_OK && reply.value == bootloader_crc32(image.data(), length));
    CHECK(std::memcmp(Flash::at(info.application_address), image.data(), length) == 0);
    reply = host(2, BOOTLOADER_READ, info.application_address + 48, 56);
    CHECK(reply.status == BOOTLOADER_OK && reply.length == 56 && std::memcmp(reply.data, image.data() + 48, 56) == 0);
    // the others still run their applications
    CHECK(host(1, BOOTLOADER_INFO).status == BOOTLOADER_APPLICATION);
    CHECK(host(2, BOOTLOADER_RESET).status == BOOTLOADER_OK && !remote.in_bootloader);
    CHECK(host(2, BOOTLOADER_INFO).status == BOOTLOADER_APPLICATION);

    // what is not a request is nobody's
    uint8_t motor_command[64] = {0x34, 0x12};
    BootloaderReply none;
    bool enter;
    CHECK(bootloader_application(motor_command, sizeof(motor_command), true, none, enter) == BootloaderFor::NOBODY);
    uint8_t short_request[4] = {BOOTLOADER_INFO};
    CHECK(bootloader_application(short_request, sizeof(short_request), true, none, enter) == BootloaderFor::NOBODY);
}

int main() {
    test_load<TestFlash<8>>();
    test_load<TestFlash<16>>();
    test_serial();
    test_relay();
    if (failures != 0) {
        std::printf("%d failed\n", failures);
        return 1;
    }
    std::printf("bootloader: all passed\n");
    return 0;
}
