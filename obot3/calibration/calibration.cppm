module;
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>

export module calibration;

export {
// What belongs to one board and the motor it is wired to, and so is in no
// file of this repository: measured there, kept in its flash, and not touched
// by a load of firmware or parameters.
//
// Two flash pages hold it, a record in each:
//
//     "OBC1" | length of the data (2), 0 (2) | sequence (4) | CRC-32 (4) | data, filled up with 0xFF to double words
//
// little endian; the CRC (zlib's) is of the length, the sequence and the
// data. The record with the higher sequence is the one that counts. A save
// writes the other page, so the power may fail at any point of it: what was
// there before still is, until the new record is complete.
//
// The data is a struct that only grows at its end. A record of an earlier
// firmware is shorter, and the rest keeps its default; one of a later firmware
// is longer, and the rest is not read.

struct CalibrationData {
    enum Valid : uint32_t {
        ELECTRICAL_ZERO = 1 << 0,
        POSITION_ZERO   = 1 << 1,
        CURRENT_BIAS    = 1 << 2,
        CURRENT_GAIN    = 1 << 3,
        PHASE_ORDER     = 1 << 4,
    };
    uint32_t valid = 0;                     // the ones that have been set
    int32_t electrical_zero = 0;            // motor encoder counts where a phase lock holds the rotor
    int32_t position_zero = 0;              // motor encoder counts where the position is 0
    float current_bias[3] = {};             // A, phases a, b, c: what the sensors read without a current
    float current_gain[3] = {1, 1, 1};      // the factors that correct the nominal gain of each
    int8_t encoder_dir = 1;                 // sign of the motor position against the encoder's
    int8_t phase_mode = 1;                  // -1: two motor wires swapped
    uint16_t reserved = 0;

    constexpr bool has(Valid which) const { return (valid & which) != 0; }
    bool operator==(const CalibrationData&) const = default;
};
static_assert(sizeof(CalibrationData) == 40, "only add to the end, in multiples of 4 bytes");

struct CalibrationRecord {
    uint32_t magic;
    uint16_t length, zero;
    uint32_t sequence;
    uint32_t crc;
    CalibrationData data;
};
static_assert(offsetof(CalibrationRecord, data) == 16 && sizeof(CalibrationRecord) % 8 == 0);
inline constexpr uint32_t calibration_magic = 0x3143424F;       // "OBC1"
inline constexpr uint32_t calibration_length_max = 1024;        // of a later firmware's data

constexpr uint32_t calibration_crc32(const uint8_t* data, uint32_t length, uint32_t crc = 0) {
    crc = ~crc;
    for (uint32_t k = 0; k < length; k++) {
        crc ^= data[k];
        for (int bit = 0; bit < 8; bit++) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320 : 0);
    }
    return ~crc;
}
inline uint32_t calibration_record_crc(const uint8_t* length_and_sequence, const uint8_t* data, uint32_t length) {
    return calibration_crc32(data, length, calibration_crc32(length_and_sequence, 8));
}

enum class CalibrationResult : uint8_t { OK,
                                         FLASH_ERROR,
                                         VERIFY_ERROR };

// Flash is the processor's, static functions:
//   at(address)                a pointer to read the flash at an address
//   erase(address)             the page at the address. 0, or error flags
//   program(address, low, high)    a double word. 0, or error flags
// page_a and page_b are the addresses of the two pages.
template <typename Flash, uint32_t page_a, uint32_t page_b>
class CalibrationStore {
    static_assert(page_a % 8 == 0 && page_b % 8 == 0 && page_a != page_b);

 public:
    // False if there is no record: data is the default then
    static bool load(CalibrationData& data) {
        data = {};
        const uint32_t page = newest();
        if (page == 0) return false;
        const uint32_t length = header(page).length;
        std::memcpy(&data, Flash::at(page + data_offset), length < sizeof(data) ? length : sizeof(data));
        return true;
    }

    // Of the record in use, 0 if there is none: how many times it has been saved
    static uint32_t sequence() {
        const uint32_t page = newest();
        return page == 0 ? 0 : header(page).sequence;
    }

    // The flash is busy for an erase and a few writes, 25 ms, and the cpu
    // waits where it needs the flash meanwhile: not with a motor running.
    // Data that is already what is stored writes nothing.
    static CalibrationResult save(const CalibrationData& data) {
        const uint32_t current = newest();
        if (current != 0 && header(current).length == sizeof(data) && std::memcmp(Flash::at(current + data_offset), &data, sizeof(data)) == 0) {
            return CalibrationResult::OK;
        }
        CalibrationRecord record{calibration_magic, sizeof(data), 0, current == 0 ? 1 : header(current).sequence + 1, 0, data};
        record.crc = calibration_record_crc(reinterpret_cast<const uint8_t*>(&record.length), reinterpret_cast<const uint8_t*>(&record.data), sizeof(data));
        const uint32_t page = current == page_a ? page_b : page_a;
        if (Flash::erase(page) != 0) return CalibrationResult::FLASH_ERROR;
        // The double word with the magic is the last one. Without it nothing
        // behind it is looked at, so a save that was cut off is never read:
        // a double word that was half programmed can fail the flash's own
        // check, which is a fault of the processor.
        uint32_t words[sizeof(record) / 4];
        std::memcpy(words, &record, sizeof(record));
        for (uint32_t i = sizeof(record) / 8; i-- > 0;) {
            if (Flash::program(page + 8 * i, words[2 * i], words[2 * i + 1]) != 0) return CalibrationResult::FLASH_ERROR;
        }
        if (std::memcmp(Flash::at(page), &record, sizeof(record)) != 0 || newest() != page) return CalibrationResult::VERIFY_ERROR;
        return CalibrationResult::OK;
    }

    // Both records away: the older one first, so that it does not come back if
    // the power fails in between
    static CalibrationResult erase() {
        const uint32_t current = newest();
        const uint32_t first = current == page_a ? page_b : page_a;
        for (const uint32_t page : {first, page_a + page_b - first}) {
            if (Flash::erase(page) != 0) return CalibrationResult::FLASH_ERROR;
        }
        return newest() == 0 ? CalibrationResult::OK : CalibrationResult::VERIFY_ERROR;
    }

 private:
    static constexpr uint32_t data_offset = offsetof(CalibrationRecord, data);
    struct Header {
        uint32_t magic;
        uint16_t length, zero;
        uint32_t sequence, crc;
    };
    static Header header(uint32_t page) {
        Header h;
        std::memcpy(&h, Flash::at(page), sizeof(h));
        return h;
    }
    static bool valid(uint32_t page) {
        uint32_t magic;
        std::memcpy(&magic, Flash::at(page), sizeof(magic));
        if (magic != calibration_magic) return false;
        const Header h = header(page);
        if (h.length == 0 || h.length > calibration_length_max) return false;
        return h.crc == calibration_record_crc(Flash::at(page) + offsetof(Header, length), Flash::at(page + data_offset), h.length);
    }
    // 0: neither page has a record
    static uint32_t newest() {
        const bool a = valid(page_a), b = valid(page_b);
        if (a && b) return static_cast<int32_t>(header(page_b).sequence - header(page_a).sequence) > 0 ? page_b : page_a;
        return a ? page_a : b ? page_b
                              : 0;
    }
};
}
