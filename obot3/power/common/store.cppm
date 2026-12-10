module;
#include <cstddef>
#include <cstdint>

export module power.store;
import power.messages;

export {
// The one small record a radio processor keeps through power off (the
// pairing), as it lies in the flash:
//
//     "OBP1" (4) | length of the data (2) | CRC-16 of the data (2) | data
//
// little endian, filled up with 0xFF to whole flash words of 16 bytes. What
// reads and writes the flash is the processor's (../wba/store.h); this is the
// bytes, so that a PC can test them.
inline constexpr uint32_t store_magic = 0x3150424F;         // "OBP1"
inline constexpr std::size_t store_header = 8, store_data_max = 96, store_word = 16;
inline constexpr std::size_t store_record_max = (store_header + store_data_max + store_word - 1) / store_word * store_word;

// The record for `data` into `record` (store_record_max bytes of room): how many bytes
// of it are to be written, a whole number of flash words. 0: the data is too long.
constexpr std::size_t store_pack(const uint8_t* data, std::size_t length, uint8_t* record) {
    if (length > store_data_max) return 0;
    uint8_t* at = record;
    put32(at, store_magic);
    put16(at, static_cast<uint16_t>(length));
    put16(at, crc16(data, length));
    for (std::size_t k = 0; k < length; k++) put8(at, data[k]);
    const std::size_t size = (store_header + length + store_word - 1) / store_word * store_word;
    while (at < record + size) put8(at, 0xFF);
    return size;
}

// The data out of what is stored, if that is a record of just this length with the right check
constexpr bool store_unpack(const uint8_t* stored, uint8_t* data, std::size_t length) {
    if (length > store_data_max) return false;
    const uint8_t* at = stored;
    if (get32(at) != store_magic) return false;
    if (get16(at) != length) return false;
    const uint16_t check = get16(at);       // (at is now at the data)
    if (check != crc16(at, length)) return false;
    for (std::size_t k = 0; k < length; k++) data[k] = at[k];
    return true;
}
}
