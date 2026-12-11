#pragma once
#include <cstdint>
#include <cstring>
#include "../bootloader_load.h"

// A flash as the STM32 have it: an erase makes a page 0xFF, programming can
// only be done to a blank word, and the first pages are the bootloader's.
template <unsigned word, int tag = 0, uint32_t flash_size = 0x10000>
struct TestFlash {
    static constexpr uint32_t word_size = word;
    static constexpr uint32_t flash_base = 0x08000000, size = flash_size, page = 0x2000, application = 0x08004000;
    static inline uint8_t memory[size];
    static inline int erases, programs, kicks;
    static inline uint32_t fail_at;     // programming this address goes wrong, without an error flag

    static void reset() {
        std::memset(memory, 0xFF, sizeof(memory));
        std::memset(memory, 0xB0, application - flash_base);     // the bootloader
        erases = programs = kicks = 0;
        fail_at = 0;
    }
    static uint32_t base() { return flash_base; }
    static uint32_t end() { return flash_base + size; }
    static uint32_t application_address() { return application; }
    static uint32_t page_size() { return page; }
    static const uint8_t* at(uint32_t address) { return memory + (address - flash_base); }
    static uint32_t erase_page(uint32_t address) {
        if (address % page != 0 || address < application || address >= end()) return 0x80;
        std::memset(memory + (address - flash_base), 0xFF, page);
        erases++;
        return 0;
    }
    static uint32_t program(uint32_t address, const uint8_t* bytes) {
        if (address % word != 0 || address < application || address + word > end()) return 0x40;
        uint8_t* to = memory + (address - flash_base);
        for (unsigned k = 0; k < word; k++) {
            if (to[k] != 0xFF) return 0x20;     // not erased
        }
        std::memcpy(to, bytes, word);
        if (address == fail_at) to[0] ^= 1;
        programs++;
        return 0;
    }
    static uint32_t crc32(uint32_t address, uint32_t length) { return bootloader_crc32(at(address), length); }
    static void kick() { kicks++; }
};
