#pragma once
#include <cstddef>
#include <cstdint>
#include "bootloader_protocol.h"

// Requests and replies of bootloader_protocol.h on a UART, or on one wire:
//
//     0xA5 | kind | length | the request or reply | CRC-16
//
// length is the bytes of the request or reply that are sent, the CRC-16
// (CCITT, from 0xFFFF) covers everything before it and goes low byte first.
// This is the framing of obot3/power/common/messages.cppm, written out again
// so that a bootloader needs nothing of an application.

inline constexpr std::size_t bootloader_serial_max = 3 + sizeof(BootloaderRequest) + 2;

constexpr uint16_t bootloader_crc16(const uint8_t* data, std::size_t length) {
    uint16_t crc = 0xFFFF;
    for (std::size_t k = 0; k < length; k++) {
        crc ^= static_cast<uint16_t>(data[k] << 8);
        for (int bit = 0; bit < 8; bit++) crc = static_cast<uint16_t>((crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1);
    }
    return crc;
}

// The bytes of a request: its header and the data it has. A WRITE says how
// much; ERASE and CRC carry a length, of four bytes; the others nothing.
constexpr std::size_t bootloader_request_size(uint8_t command, uint8_t length) {
    const std::size_t data = command == BOOTLOADER_WRITE ? length : (command == BOOTLOADER_ERASE || command == BOOTLOADER_CRC) ? 4
                                                                                                                               : 0;
    return BOOTLOADER_HEADER_SIZE + (data > sizeof(BootloaderRequest::data) ? sizeof(BootloaderRequest::data) : data);
}
constexpr std::size_t bootloader_reply_size(uint8_t length) {
    return BOOTLOADER_HEADER_SIZE + (length > sizeof(BootloaderReply::data) ? sizeof(BootloaderReply::data) : length);
}

// The frame for `length` bytes of a request or reply. `frame` holds
// bootloader_serial_max bytes; returns how many there are to send.
constexpr std::size_t bootloader_serial_frame(uint8_t kind, const uint8_t* message, std::size_t length, uint8_t* frame) {
    if (length > sizeof(BootloaderRequest)) length = sizeof(BootloaderRequest);
    frame[0] = BOOTLOADER_SERIAL_START;
    frame[1] = kind;
    frame[2] = static_cast<uint8_t>(length);
    for (std::size_t k = 0; k < length; k++) frame[3 + k] = message[k];
    const uint16_t crc = bootloader_crc16(frame, 3 + length);
    frame[3 + length] = static_cast<uint8_t>(crc);
    frame[4 + length] = static_cast<uint8_t>(crc >> 8);
    return 5 + length;
}

// The receiving end: bytes go in one at a time as the UART has them, and a
// complete frame with the right check comes out. Anything else is dropped and
// the search for a start byte goes on.
struct BootloaderSerialReceiver {
    uint8_t frame[bootloader_serial_max]{};
    std::size_t count = 0;

    // true when `byte` completed a frame: kind(), length() and payload() are then valid until the next call
    constexpr bool put(uint8_t byte) {
        if (count == 0 && byte != BOOTLOADER_SERIAL_START) return false;
        if (count == 2 && byte > sizeof(BootloaderRequest)) {       // a length no frame has
            count = 0;
            return false;
        }
        frame[count++] = byte;
        if (count < 3 || count < static_cast<std::size_t>(3 + frame[2] + 2)) return false;
        const std::size_t body = 3 + static_cast<std::size_t>(frame[2]);
        const uint16_t sent = static_cast<uint16_t>(frame[body] | (frame[body + 1] << 8));
        count = 0;
        return sent == bootloader_crc16(frame, body);
    }
    constexpr uint8_t kind() const { return frame[1]; }
    constexpr uint8_t length() const { return frame[2]; }
    constexpr const uint8_t* payload() const { return frame + 3; }
};

// A request out of what a frame (serial or can) brought: the bytes that were
// not sent are 0. False for less than a header.
inline bool bootloader_request_from(const uint8_t* bytes, std::size_t length, BootloaderRequest& request) {
    if (length < BOOTLOADER_HEADER_SIZE) return false;
    if (length > sizeof(request)) length = sizeof(request);
    request = BootloaderRequest{};
    uint8_t* to = reinterpret_cast<uint8_t*>(&request);
    for (std::size_t k = 0; k < length; k++) to[k] = bytes[k];
    return true;
}
