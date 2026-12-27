// Fuzz test of calibration/calibration.cppm: any content of the flash's two
// pages, and then saves and erases that lose their power at any point. A load
// never reads beyond a page, and what a save has stored is what the next load
// gives, or after a loss of power what was there before.
#include "fuzz.h"
import calibration;

struct Data {
    static constexpr uint16_t id = 2;
    uint32_t valid = 0;
    uint32_t values[7] = {};
    bool operator==(const Data&) const = default;
};
constexpr uint32_t page_size = 2048, base = 0x08078000, page_a = base, page_b = base + 0x1000;

// Two pages 4K apart, each of them alone on the heap so that a byte beyond one is found
struct Flash {
    static inline uint8_t* page[2];
    static inline int steps_left;           // erases and double words until the power fails: -1 never
    static uint8_t* at_page(uint32_t address, uint32_t length) {
        const int n = address >= page_b ? 1 : 0;
        const uint32_t start = n ? page_b : page_a;
        REQUIRE(address >= start && address + length <= start + page_size);
        return page[n] + (address - start);
    }
    static const uint8_t* at(uint32_t address) { return at_page(address, 0); }
    static bool power() { return steps_left != 0 && (steps_left < 0 || steps_left-- > 0); }
    static uint32_t erase(uint32_t address) {
        REQUIRE(address == page_a || address == page_b);
        if (power()) std::memset(at_page(address, page_size), 0xFF, page_size);
        return 0;
    }
    static uint32_t program(uint32_t address, uint32_t low, uint32_t high) {
        REQUIRE(address % 8 == 0);
        uint8_t* to = at_page(address, 8);
        if (!power()) return 0;
        for (int i = 0; i < 8; i++) REQUIRE(to[i] == 0xFF);     // only onto what was erased
        std::memcpy(to, &low, 4);
        std::memcpy(to + 4, &high, 4);
        return 0;
    }
};
using Store = CalibrationStore<Data, Flash, page_a, page_b>;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    FuzzInput input(data, size);
    Flash::page[0] = new uint8_t[page_size];
    Flash::page[1] = new uint8_t[page_size];
    Flash::steps_left = -1;
    // The pages: erased, with the beginning of each from the input
    for (uint8_t* page : Flash::page) {
        std::memset(page, 0xFF, page_size);
        const uint32_t length = input.word() % 1200;
        input.bytes(page, length);
    }

    Data stored{};
    bool has = Store::load(stored);
    REQUIRE(has || stored == Data{});
    REQUIRE((Store::sequence() != 0) == has || !has);

    while (!input.empty()) {
        const uint8_t op = input.byte();
        Flash::steps_left = op & 0x80 ? input.byte() % 12 : -1;
        const bool power_stays = Flash::steps_left < 0;
        if (op & 1) {
            const CalibrationResult result = Store::erase();
            Flash::steps_left = -1;
            Data after{};
            const bool has_after = Store::load(after);
            if (power_stays) {
                REQUIRE(result == CalibrationResult::OK && !has_after && after == Data{});
                has = false;
                stored = {};
            } else {
                REQUIRE(!has_after || (has && after == stored));    // gone, or still what it was
                has = has_after;
                stored = after;
            }
        } else {
            Data next{};
            next.valid = input.dword();
            for (auto& value : next.values) value = input.byte();
            const uint32_t sequence = Store::sequence();
            const CalibrationResult result = Store::save(next);
            Flash::steps_left = -1;
            Data after{};
            const bool has_after = Store::load(after);
            if (power_stays) {
                REQUIRE(result == CalibrationResult::OK && has_after && after == next);
                REQUIRE(Store::sequence() == sequence + 1 || (has && stored == next && Store::sequence() == sequence));
            } else {
                // the new one or the one before: never something else, and never nothing where there was one
                REQUIRE((has_after && after == next) || (has_after == has && after == stored));
            }
            has = has_after;
            stored = after;
        }
    }
    delete[] Flash::page[0];
    delete[] Flash::page[1];
    return 0;
}
