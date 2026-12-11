#pragma once
#include <stdint.h>

// How a host loads flash through an obot3 bootloader. A host sends a request
// and gets exactly one reply, sent when the request is done, so it sends the
// next request when the reply is in. A reply repeats the command, with
// BOOTLOADER_REPLY set, and the sequence number of its request. Words are
// little endian.
//
//   command  request                         reply
//   INFO     -                               value: protocol version, data: a BootloaderInfo
//   ERASE    address, data: uint32 length    the pages that overlap the range are erased, unless
//                                            they are blank already
//   WRITE    address, length, data           length bytes are written and compared. The address is a
//                                            multiple of BootloaderInfo.write_size and the pages are
//                                            erased. A length that is not a multiple of it is filled
//                                            up with 0xFF.
//   READ     address, length                 length, data
//   CRC      address, data: uint32 length    value: the crc32 (zlib) of the range
//   RESET    -                               the node resets once the reply is out, into the application
//                                            if there is one
//   ENTER    -                               nothing here. An application takes this one request and
//                                            resets into the bootloader once its reply is out: the way
//                                            in that needs no text api
//
// ERASE and WRITE take ranges in the application's flash, from
// BootloaderInfo.application_address to flash_end; READ and CRC anywhere in
// the flash. On an error the reply has a status other than BOOTLOADER_OK and,
// for BOOTLOADER_FLASH_ERROR, the error flags of the flash status register as
// its value. A WRITE can be repeated: data that is already there is not an
// error. On the STM32G474 an erase takes about 25 ms per page, a full WRITE
// 0.6 ms.
//
// The transports
//
//   can fd   a request is a frame on the node's obot command id (1 << 7 |
//            address), its reply one on the status id (3 << 7 | address). The
//            node holds three requests, so a host may send a WRITE while the
//            reply to the one before is still out, which keeps the flash busy
//            all the time.
//   serial   (a UART, or one wire that both ends send on in turn) a frame is
//                0xA5 | kind | length | the request or reply | CRC-16
//            with kind BOOTLOADER_SERIAL_REQUEST or _REPLY, length the bytes
//            of the request or reply that are sent (8 to 64: what the can
//            frame would hold) and the CRC-16 (CCITT, from 0xFFFF, low byte
//            first) over everything before it: bootloader_serial.h. It is the
//            framing of the power board's processors (obot3/power), so an
//            application there tells these frames from its own by their kind.
//            A node only ever sends a reply, so on one wire the host is the
//            one that decides who speaks. One request at a time.
//
// Nodes behind nodes
//
// A node that has no bus to the host is reached through the application of
// one that has: `route` in a request is the number of nodes it is still to be
// passed on by. An application that gets a request with a route other than 0
// takes one off and sends it on to the node behind it; the reply comes back
// the same way, as it is. So for the power board, whose main controller is on
// the can bus, with the radio processor behind it and the remote behind that
// on the dock: route 0 is the main controller, 1 the radio processor, 2 the
// remote, all on the main controller's can id.
//
// Only applications pass requests on (bootloader_relay.h). A bootloader
// answers a routed request with BOOTLOADER_NO_ROUTE: it has everything that
// its board switches turned off, and that is as a rule what powers the node
// behind it, or the host. An application answers what is for itself with
// BOOTLOADER_APPLICATION, except ENTER. A host that wants to load a node
// behind others therefore asks INFO first: BOOTLOADER_APPLICATION means send
// ENTER and ask again.
//
// The route byte was reserved (and not looked at) in protocol version 1: a
// host must not send a routed request through a node that says version 1.
//
// A MotorCommand with the mode BOARD_RESET on the same can id resets the node
// as RESET does, without a reply: it is how a host resets an application, and
// so it also gets a node out of the bootloader (motor_util set --mode reset).
//
// The commands of the earlier bootloader, 0 and 1 without replies, are not
// accepted; it in turn ignores the commands here, so a host can tell the two
// apart with an INFO request.

enum {
    BOOTLOADER_INFO  = 0x10,
    BOOTLOADER_ERASE = 0x11,
    BOOTLOADER_WRITE = 0x12,
    BOOTLOADER_READ  = 0x13,
    BOOTLOADER_CRC   = 0x14,
    BOOTLOADER_RESET = 0x15,
    BOOTLOADER_ENTER = 0x16,
    BOOTLOADER_REPLY = 0x80,
};

enum {
    BOOTLOADER_OK,
    BOOTLOADER_BAD_COMMAND,
    BOOTLOADER_BAD_RANGE,       // address or length outside of what the command takes
    BOOTLOADER_FLASH_ERROR,
    BOOTLOADER_VERIFY_ERROR,    // the flash does not read back as written
    BOOTLOADER_NO_ROUTE,        // a route other than 0 at a node that passes nothing on
    BOOTLOADER_APPLICATION,     // this is the application: it takes ENTER, and does not load
};

enum { BOOTLOADER_PROTOCOL_VERSION = 2 };

enum {
    BOOTLOADER_SERIAL_START   = 0xA5,
    BOOTLOADER_SERIAL_REQUEST = 0x10,
    BOOTLOADER_SERIAL_REPLY   = 0x11,
};
enum { BOOTLOADER_HEADER_SIZE = 8 };    // of a request and of a reply, before the data

struct BootloaderRequest {
    uint8_t command;
    uint8_t sequence;           // comes back in the reply
    uint8_t length;             // bytes of data, WRITE and READ
    uint8_t route;              // nodes this is still to be passed on by: 0 is for the node that gets it
    uint32_t address;
    uint8_t data[56];
};

struct BootloaderReply {
    uint8_t command;
    uint8_t sequence;
    uint8_t status;
    uint8_t length;             // bytes of data
    uint32_t value;
    uint8_t data[56];
};

struct BootloaderInfo {
    uint32_t application_address;
    uint32_t flash_end;
    uint32_t page_size;
    uint32_t max_data;          // bytes of data in a WRITE or READ
    uint32_t write_size;        // a WRITE's address is a multiple of this (not sent by version 1: 8)
};
