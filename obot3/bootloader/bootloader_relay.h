#pragma once
#include <cstddef>
#include <cstdint>
#include "bootloader_protocol.h"

// An application's part in bootloader_protocol.h. It does two things with a
// request that reaches it:
//
// - one for a node behind it (route other than 0) it passes on, with one taken
//   off the route, on whatever leads there; a reply that comes back on that
//   it passes to where requests come from, as it is. Nothing is kept between
//   the two: the host matches replies to requests by their sequence numbers,
//   and repeats a request whose reply got lost.
// - one for itself it answers: BOOTLOADER_APPLICATION, or for an ENTER
//   BOOTLOADER_OK, after which it resets into its bootloader.
//
// An application passes requests on and a bootloader does not, because it is
// the application that keeps its board switched on: what it switches is as a
// rule the supply of the node behind it, or of the host.

enum class BootloaderFor : uint8_t {
    NOBODY,     // not a request
    HERE,       // reply is filled in: send it. With `enter` set, reset into the bootloader when it is out
    BEHIND,     // the request, changed for the next node: send it on
};

// `bytes` is a request as a frame brought it, `length` its bytes. For BEHIND
// they are changed in place and go on as they are, with the same length.
// `has_bootloader`: this node has one to ENTER.
constexpr BootloaderFor bootloader_application(uint8_t* bytes, std::size_t length, bool has_bootloader, BootloaderReply& reply, bool& enter) {
    enter = false;
    if (length < BOOTLOADER_HEADER_SIZE || bytes[0] < BOOTLOADER_INFO || bytes[0] > BOOTLOADER_ENTER) return BootloaderFor::NOBODY;
    if (bytes[3] != 0) {        // BootloaderRequest.route
        bytes[3]--;
        return BootloaderFor::BEHIND;
    }
    reply = BootloaderReply{};
    reply.command = bytes[0] | BOOTLOADER_REPLY;
    reply.sequence = bytes[1];
    reply.value = BOOTLOADER_PROTOCOL_VERSION;
    if (bytes[0] == BOOTLOADER_ENTER && has_bootloader) {
        enter = true;
    } else {
        reply.status = bytes[0] == BOOTLOADER_ENTER ? BOOTLOADER_BAD_COMMAND : BOOTLOADER_APPLICATION;
    }
    return BootloaderFor::HERE;
}
