// Fuzz test of text_api.h: any text as a request to the variables, as a gdb
// packet and as a number, with a reply of any size
#include <cmath>
#include <string>
#include "fuzz.h"
#include "text_api.h"

static float gain;
static int64_t count;
constexpr TextVariable variables[] = {
    text_float("kp", [] { return gain; }, [](float v) { gain = v; }),
    text_float("measured", [] { return 2 * gain; }),
    text_int("count", [] { return count; }, [](int64_t v) { count = v; }),
    text_int("fixed", [] { return static_cast<int64_t>(-3); }),
};

struct Memory {
    static constexpr uint32_t base = 0x20000000, size = 300;
    static inline uint8_t bytes[size];
    static uint32_t in_range(uint32_t address, uint32_t length) {
        if (address < base || address >= base + size) return 0;
        return length < base + size - address ? length : base + size - address;
    }
    static uint32_t read(uint32_t address, uint8_t* data, uint32_t length) {
        REQUIRE(length <= 256);                 // what a packet takes
        const uint32_t n = in_range(address, length);
        if (n != 0) std::memcpy(data, bytes + (address - base), n);
        return n;
    }
    static uint32_t write(uint32_t address, const uint8_t* data, uint32_t length) {
        REQUIRE(length <= 256);
        const uint32_t n = in_range(address, length);
        if (n != 0) std::memcpy(bytes + (address - base), data, n);
        return n;
    }
};

static void request(const char* text, TextOut& out) {
    if (text[0] == '$') gdb_request<Memory>(text, out, request);
    else text_variable_request(variables, text, out);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    FuzzInput input(data, size);
    // the reply's room: mostly small, where the ends are
    const uint32_t capacity = 1 + input.byte() % 64 * (input.byte() % 4 == 0 ? 16 : 1);
    std::string text(input.left(), 0);
    input.bytes(reinterpret_cast<uint8_t*>(text.data()), text.size());

    // a reply buffer of exactly its size on the heap, so that a byte beyond it is found
    char* const reply = new char[capacity];
    TextOut out(reply, capacity);
    request(text.c_str(), out);
    REQUIRE(out.length() < capacity && out.text()[out.length()] == 0 && std::strlen(out.text()) == out.length());
    REQUIRE(out.room() == capacity - 1 - out.length());
    delete[] reply;

    // as a number: a float that is one, and its text is the same number again
    float value = 0;
    if (text_to_float(text.c_str(), value)) {
        REQUIRE(std::isfinite(value));
        char number[16];
        const uint32_t length = float_to_text(value, number);
        REQUIRE(length >= 1 && length < sizeof(number));
        number[length] = 0;
        float back = 0;
        if (std::fabs(value) < 3.4028e38f) {    // the largest ones can be beyond a float in 7 digits
            REQUIRE(text_to_float(number, back));
            REQUIRE(std::fabs(back - value) <= std::fabs(value) * 2e-6f + 1e-44f);
        }
    }
    return 0;
}
