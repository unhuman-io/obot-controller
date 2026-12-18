module;
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <type_traits>

export module calibration;

export {
// What is measured on one board, and so is in no file of this repository: kept
// in the end of its flash, which a load of firmware doesn't touch. Everything
// that is known when the firmware is built stays in the firmware.
//
// What there is to keep is the project's to say, with a struct of its own:
//
//     struct MyCalibration {
//         static constexpr uint16_t id = 1;   // another number for every project
//         uint32_t valid = 0;                 // ...
//     };
//
// The project also keeps the end of the flash free of its code, see
// add_calibration() in obot3/CMakeLists.txt.
//
// Two flash pages hold it, a record in each:
//
//     "OBC1" | length of the data (2), id (2) | sequence (4) | CRC-32 (4) | data
//
// little endian; the CRC (zlib's) is of the length, the id, the sequence and
// the data. The record with the higher sequence is the one that counts. A save
// writes the other page, so the power may fail at any point of it: what was
// there before still is, until the new record is complete. A record with
// another project's id is none.
//
// The struct only grows at its end. A record of an earlier firmware is
// shorter, and the rest keeps its default; one of a later firmware is longer,
// and the rest is not read.

inline constexpr uint32_t calibration_magic = 0x3143424F;       // "OBC1"
inline constexpr uint32_t calibration_length_max = 1024;        // of a later firmware's data

struct CalibrationHeader {
    uint32_t magic;
    uint16_t length, id;
    uint32_t sequence, crc;
};
static_assert(sizeof(CalibrationHeader) == 16);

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
template <typename Data, typename Flash, uint32_t page_a, uint32_t page_b>
class CalibrationStore {
    static_assert(page_a % 8 == 0 && page_b % 8 == 0 && page_a != page_b);
    static_assert(std::is_trivially_copyable_v<Data> && sizeof(Data) % 8 == 0 && sizeof(Data) <= calibration_length_max,
                  "the data is written as it is, in double words");

 public:
    // False if there is no record: data is the default then
    static bool load(Data& data) {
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
    static CalibrationResult save(const Data& data) {
        const uint32_t current = newest();
        if (current != 0 && header(current).length == sizeof(data) && std::memcmp(Flash::at(current + data_offset), &data, sizeof(data)) == 0) {
            return CalibrationResult::OK;
        }
        struct Record {
            CalibrationHeader header;
            Data data;
        } record{{calibration_magic, sizeof(data), Data::id, current == 0 ? 1 : header(current).sequence + 1, 0}, data};
        record.header.crc = calibration_record_crc(reinterpret_cast<const uint8_t*>(&record.header.length), reinterpret_cast<const uint8_t*>(&record.data), sizeof(data));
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
    static constexpr uint32_t data_offset = sizeof(CalibrationHeader);
    using Header = CalibrationHeader;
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
        if (h.id != Data::id || h.length == 0 || h.length > calibration_length_max) return false;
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
