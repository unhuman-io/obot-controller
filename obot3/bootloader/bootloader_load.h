#pragma once
#include <cstdint>
#include <cstring>
#include "bootloader_protocol.h"

// What a bootloader does with a request of bootloader_protocol.h, whatever it
// came in on: bootloader_load<Flash>(request, reply) fills in the reply. It is
// the same for every processor and transport; `Flash` is the processor's
// part, a struct of static functions:
//
//   word_size                  bytes that are programmed at once (8 on the STM32G4, 16 on the STM32WBA)
//   base(), end()              the flash
//   application_address()      where the bootloader ends: only from here on is erased and written
//   page_size()
//   at(address)                a pointer to read the flash at an address
//   erase_page(address)        0, or the error flags of the flash
//   program(address, bytes)    writes word_size bytes at a multiple of word_size: 0 or the error flags
//   crc32(address, length)     zlib's (bootloader_crc32() below, where there is no hardware for it)
//   kick()                     the watchdog, between pages
//
// The reply's command and sequence are the caller's to fill in, as it is the
// one that knows a request from noise. Returns true for a RESET: the caller
// resets when the reply is out.

inline uint32_t bootloader_crc32(const uint8_t* data, uint32_t length, uint32_t crc = 0) {
    static constexpr uint32_t table[16] = {0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
                                           0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C};
    crc = ~crc;
    for (uint32_t k = 0; k < length; k++) {
        crc ^= data[k];
        crc = table[crc & 15] ^ (crc >> 4);
        crc = table[crc & 15] ^ (crc >> 4);
    }
    return ~crc;
}

// [address, address + length) inside [low, high)
constexpr bool bootloader_in_range(uint32_t address, uint32_t length, uint32_t low, uint32_t high) {
    return address >= low && address <= high && length <= high - address;
}

template <typename Flash>
constexpr uint32_t bootloader_max_data = sizeof(BootloaderRequest::data) / Flash::word_size * Flash::word_size;

template <typename Flash>
bool bootloader_blank(uint32_t address, uint32_t length) {
    const uint8_t* p = Flash::at(address);
    for (uint32_t k = 0; k + 4 <= length; k += 4) {
        uint32_t word;
        std::memcpy(&word, p + k, 4);
        if (word != 0xFFFFFFFF) return false;
    }
    return true;
}

template <typename Flash>
bool bootloader_load(const BootloaderRequest& request, BootloaderReply& reply) {
    const uint32_t address = request.address;
    if (request.route != 0) {       // for a node behind this one, and a bootloader has none
        reply.status = BOOTLOADER_NO_ROUTE;
        return false;
    }
    switch (request.command) {
        case BOOTLOADER_INFO: {
            const BootloaderInfo info = {Flash::application_address(), Flash::end(), Flash::page_size(), bootloader_max_data<Flash>, Flash::word_size};
            reply.value = BOOTLOADER_PROTOCOL_VERSION;
            reply.length = sizeof(info);
            std::memcpy(reply.data, &info, sizeof(info));
            break;
        }
        case BOOTLOADER_ERASE: {
            uint32_t length;
            std::memcpy(&length, request.data, sizeof(length));
            if (!bootloader_in_range(address, length, Flash::application_address(), Flash::end())) {
                reply.status = BOOTLOADER_BAD_RANGE;
                break;
            }
            const uint32_t page_size = Flash::page_size();
            for (uint32_t page = address & ~(page_size - 1); page < address + length; page += page_size) {
                Flash::kick();
                if (bootloader_blank<Flash>(page, page_size)) continue;     // much faster than the erase
                if (const uint32_t errors = Flash::erase_page(page); errors != 0) {
                    reply.status = BOOTLOADER_FLASH_ERROR;
                    reply.value = errors;
                    break;
                }
            }
            break;
        }
        case BOOTLOADER_WRITE: {
            const uint32_t length = request.length;
            if (length > bootloader_max_data<Flash> || address % Flash::word_size != 0 ||
                !bootloader_in_range(address, length, Flash::application_address(), Flash::end())) {
                reply.status = BOOTLOADER_BAD_RANGE;
                break;
            }
            // A request that is repeated because its reply was lost finds its data there
            if (std::memcmp(Flash::at(address), request.data, length) == 0) break;
            uint8_t words[sizeof(request.data)];
            std::memset(words, 0xFF, sizeof(words));    // up to the next word
            std::memcpy(words, request.data, length);
            for (uint32_t done = 0; done < length; done += Flash::word_size) {
                if (const uint32_t errors = Flash::program(address + done, words + done); errors != 0) {
                    reply.status = BOOTLOADER_FLASH_ERROR;
                    reply.value = errors;
                    return false;
                }
            }
            if (std::memcmp(Flash::at(address), request.data, length) != 0) reply.status = BOOTLOADER_VERIFY_ERROR;
            break;
        }
        case BOOTLOADER_READ:
            if (request.length > sizeof(reply.data) || !bootloader_in_range(address, request.length, Flash::base(), Flash::end())) {
                reply.status = BOOTLOADER_BAD_RANGE;
                break;
            }
            reply.length = request.length;
            std::memcpy(reply.data, Flash::at(address), request.length);
            break;
        case BOOTLOADER_CRC: {
            uint32_t length;
            std::memcpy(&length, request.data, sizeof(length));
            if (!bootloader_in_range(address, length, Flash::base(), Flash::end())) {
                reply.status = BOOTLOADER_BAD_RANGE;
                break;
            }
            reply.value = Flash::crc32(address, length);
            break;
        }
        case BOOTLOADER_RESET:
            return true;
        case BOOTLOADER_ENTER:      // it is in
            break;
        default:
            reply.status = BOOTLOADER_BAD_COMMAND;
            break;
    }
    return false;
}
