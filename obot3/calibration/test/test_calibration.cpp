// The calibration record on a flash that loses its power: every point of a
// save and of an erase
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
import calibration;

static int checks, failures;
#define CHECK(condition) \
    do { \
        checks++; \
        if (!(condition)) { \
            failures++; \
            std::printf("line %d: %s\n", __LINE__, #condition); \
        } \
    } while (0)

struct CalibrationData {
    static constexpr uint16_t id = 7;
    uint32_t valid = 0;
    int32_t electrical_zero = 0;
    float current_gain[3] = {1, 1, 1};
    int8_t encoder_dir = 1;
    int8_t reserved[3] = {};
    uint32_t more[2] = {};
    bool operator==(const CalibrationData&) const = default;
};
static_assert(sizeof(CalibrationData) == 32);
struct OtherProject {
    static constexpr uint16_t id = 8;
    float number = 5;
    uint32_t reserved = 0;
};

constexpr uint32_t page_size = 4096, base = 0x08078000, page_a = base, page_b = base + page_size;

// steps_left: erases and double words until the power fails, and from there on
// nothing is done. The word that it fails in is half programmed, and reading
// it is a fault.
struct Flash {
    static inline uint8_t memory[2 * page_size];
    static inline bool broken[2 * page_size / 8];
    static inline int steps_left = -1, erases, programs, broken_reads;
    static inline bool fail;

    static void blank() {
        std::memset(memory, 0xFF, sizeof(memory));
        std::memset(broken, 0, sizeof(broken));
        steps_left = -1;
        erases = programs = broken_reads = 0;
        fail = false;
    }
    static const uint8_t* at(uint32_t address) {
        if (broken[(address - base) / 8]) broken_reads++;
        return memory + (address - base);
    }
    static bool power() { return steps_left != 0 && (steps_left < 0 || steps_left-- > 0); }
    static uint32_t erase(uint32_t address) {
        CHECK(address == page_a || address == page_b);
        if (fail) return 1;
        if (!power()) return 0;
        std::memset(memory + (address - base), 0xFF, page_size);
        std::memset(broken + (address - base) / 8, 0, page_size / 8);
        erases++;
        return 0;
    }
    static uint32_t program(uint32_t address, uint32_t low, uint32_t high) {
        if (steps_left == 1) {      // in the middle of this one
            steps_left = 0;
            memory[address - base] &= low & 0xF0;
            broken[(address - base) / 8] = true;
            return 0;
        }
        if (!power()) return 0;
        uint8_t* to = memory + (address - base);
        for (int i = 0; i < 8; i++) CHECK(to[i] == 0xFF);
        std::memcpy(to, &low, 4);
        std::memcpy(to + 4, &high, 4);
        programs++;
        return 0;
    }
};
using Store = CalibrationStore<CalibrationData, Flash, page_a, page_b>;
using OtherStore = CalibrationStore<OtherProject, Flash, page_a, page_b>;

static CalibrationData example(int n) {
    CalibrationData d;
    d.valid = 9;
    d.electrical_zero = 1000 * n;
    d.current_gain[1] = 0.975f;
    d.encoder_dir = -1;
    return d;
}

int main() {
    const uint8_t digits[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    CHECK(calibration_crc32(digits, 9) == 0xCBF43926);

    // a new board
    Flash::blank();
    CalibrationData data = example(9);
    CHECK(!Store::load(data) && data == CalibrationData{} && Store::sequence() == 0);

    // saves, one page after the other
    for (int n = 1; n <= 5; n++) {
        CHECK(Store::save(example(n)) == CalibrationResult::OK);
        CHECK(Store::load(data) && data == example(n));
        CHECK(Store::sequence() == static_cast<uint32_t>(n));
    }
    CHECK(Flash::erases == 5);
    CHECK(Store::save(example(5)) == CalibrationResult::OK && Flash::erases == 5);      // nothing new

    // the power fails at every step of a save, in both pages: the old data or the new, never anything else
    for (int round = 0; round < 2; round++) {
        for (int steps = 0; steps < 9; steps++) {
            Flash::blank();
            for (int n = 0; n <= round; n++) Store::save(example(n));
            Flash::steps_left = steps;
            Store::save(example(7));
            Flash::steps_left = -1;
            Flash::broken_reads = 0;
            CHECK(Store::load(data));
            CHECK(data == example(round) || data == example(7));
            CHECK((data == example(7)) == (steps == 8));        // an erase, 6 double words, and one more not to be cut off in the last
            if (steps != 7) CHECK(Flash::broken_reads == 0);    // 7: in the word with the magic itself
            CHECK(Store::save(example(8)) == CalibrationResult::OK && Store::load(data) && data == example(8));
        }
    }
    // and of an erase: the data, or none
    for (int steps = 0; steps < 3; steps++) {
        Flash::blank();
        Store::save(example(1));
        Store::save(example(2));
        Flash::steps_left = steps;
        Store::erase();
        Flash::steps_left = -1;
        if (steps < 2) CHECK(Store::load(data) && data == example(2));
        else CHECK(!Store::load(data));
    }

    // a bit that has changed
    for (int at : {4, 6, 8, 12, 16, 47}) {
        Flash::blank();
        Store::save(example(1));
        Store::save(example(2));
        Flash::memory[page_size + at] ^= 1;
        CHECK(Store::load(data) && data == example(1));
    }
    // a flash that does not work
    Flash::blank();
    Flash::fail = true;
    CHECK(Store::save(example(1)) == CalibrationResult::FLASH_ERROR && Store::erase() == CalibrationResult::FLASH_ERROR);

    // records of an earlier and of a later firmware
    for (const uint16_t length : {uint16_t{8}, uint16_t{80}}) {
        Flash::blank();
        uint8_t bytes[80] = {};
        const CalibrationData e = example(3);
        std::memcpy(bytes, &e, sizeof(e));
        const uint32_t head[2] = {static_cast<uint32_t>(length | CalibrationData::id << 16), 41};
        const uint32_t crc = calibration_record_crc(reinterpret_cast<const uint8_t*>(head), bytes, length);
        std::memcpy(Flash::memory, &calibration_magic, 4);
        std::memcpy(Flash::memory + 4, head, 8);
        std::memcpy(Flash::memory + 12, &crc, 4);
        std::memcpy(Flash::memory + 16, bytes, length);
        CHECK(Store::load(data) && data.electrical_zero == 3000 && Store::sequence() == 41);
        CHECK(data.current_gain[1] == (length == 8 ? 1.f : 0.975f));
        CHECK(Store::save(data) == CalibrationResult::OK && Store::sequence() == 42);
    }

    // another project's firmware on the board: its data is none of this one's, either way
    Flash::blank();
    Store::save(example(1));
    Store::save(example(2));
    OtherProject other{.number = 1};
    CHECK(!OtherStore::load(other) && other.number == 5 && OtherStore::sequence() == 0);
    other.number = 3;
    CHECK(OtherStore::save(other) == CalibrationResult::OK && OtherStore::load(other) && other.number == 3);
    CHECK(!Store::load(data) || data == example(2) || data == example(1));

    // the sequence goes around
    Flash::blank();
    Store::save(example(1));
    uint32_t head[2] = {sizeof(CalibrationData) | CalibrationData::id << 16, 0xFFFFFFFF};
    const uint32_t crc = calibration_record_crc(reinterpret_cast<const uint8_t*>(head), Flash::memory + 16, sizeof(CalibrationData));
    std::memcpy(Flash::memory + 4, head, 8);
    std::memcpy(Flash::memory + 12, &crc, 4);
    CHECK(Store::save(example(2)) == CalibrationResult::OK && Store::load(data) && data == example(2));

    std::printf("calibration: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
