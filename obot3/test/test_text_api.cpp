// Host test of text_api.h and calibration/calibration_text.h: numbers as text
// and back, a reply that does not fit, the variables, the gdb packets and the
// calibration requests, each with what a host may send that it should not
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <string>
#include "text_api.h"
#include "calibration/calibration_text.h"

static int checks, failures;
#define CHECK(condition) \
    do { \
        checks++; \
        if (!(condition)) { \
            failures++; \
            std::printf("line %d: %s\n", __LINE__, #condition); \
        } \
    } while (0)

// ---- what the requests work on

static float gain = 1.5f;
static int64_t counter = 7;
static int sets;
constexpr TextVariable variables[] = {
    text_float("kp", [] { return gain; }, [](float v) { gain = v; sets++; }),
    text_float("kpx", [] { return 2 * gain; }),
    text_int("count", [] { return counter; }, [](int64_t v) { counter = v; sets++; }),
    text_int("fixed", [] { return static_cast<int64_t>(-3); }),
};

// 64 bytes of memory at 0x20000000, and nothing around it
struct Memory {
    static constexpr uint32_t base = 0x20000000, size = 64;
    static inline uint8_t bytes[size];
    static inline int reads, writes;
    static uint32_t in_range(uint32_t address, uint32_t length) {
        if (address < base || address >= base + size) return 0;
        return length < base + size - address ? length : base + size - address;
    }
    static uint32_t read(uint32_t address, uint8_t* data, uint32_t length) {
        reads++;
        const uint32_t n = in_range(address, length);
        if (n != 0) std::memcpy(data, bytes + (address - base), n);
        return n;
    }
    static uint32_t write(uint32_t address, const uint8_t* data, uint32_t length) {
        writes++;
        const uint32_t n = in_range(address, length);
        if (n != 0) std::memcpy(bytes + (address - base), data, n);
        return n;
    }
};

static std::string monitor_request;
static void monitor(const char* request, TextOut& out) {
    monitor_request = request;
    if (std::strcmp(request, "long") == 0) {
        for (int i = 0; i < 300; i++) out.put('x');
    } else {
        out.put("reply to ");
        out.put(request);
    }
}

// The reply to a gdb packet, in a buffer of the given size with guard bytes behind it
static std::string gdb(const std::string& request, uint32_t capacity = 1000) {
    static char buffer[1100];
    std::memset(buffer, 0x55, sizeof(buffer));
    TextOut out(buffer, capacity);
    gdb_request<Memory>(request.c_str(), out, monitor);
    CHECK(out.length() < capacity && buffer[out.length()] == 0 && std::strlen(buffer) == out.length());
    for (uint32_t i = capacity; i < sizeof(buffer); i++) {
        if (buffer[i] != 0x55) {
            CHECK(!"written beyond the reply's buffer");
            break;
        }
    }
    return buffer;
}

static std::string hex(const std::string& text) {
    std::string out;
    char pair[3];
    for (const unsigned char c : text) {
        std::snprintf(pair, sizeof(pair), "%02x", c);
        out += pair;
    }
    return out;
}

static std::string variable(const char* request, bool expected = true) {
    char buffer[64];
    TextOut out(buffer, sizeof(buffer));
    CHECK(text_variable_request(variables, request, out) == expected);
    return buffer;
}

// A calibration store that does what it is told
struct Data {
    int value = 0;
};
struct Store {
    static inline int loads, saves, erases;
    static inline bool has = true;
    static inline CalibrationResult result = CalibrationResult::OK;
    static bool load(Data& data) {
        loads++;
        if (has) data.value = 42;
        return has;
    }
    static CalibrationResult save(const Data&) {
        saves++;
        return result;
    }
    static CalibrationResult erase() {
        erases++;
        return result;
    }
};
static std::string calibration(const char* request, Data& data, bool allowed, bool expected = true) {
    char buffer[64];
    TextOut out(buffer, sizeof(buffer));
    CHECK(calibration_request<Store>(request, data, allowed, out) == expected);
    return buffer;
}

static uint32_t random_state = 12345;
static uint32_t random32() {
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state;
}

static std::string float_text(float value) {
    char buffer[32];
    std::memset(buffer, 0x55, sizeof(buffer));
    const uint32_t length = float_to_text(value, buffer);
    CHECK(length >= 1 && length <= 15);         // "room for 16 characters", with the 0 that a caller adds
    CHECK(static_cast<unsigned char>(buffer[16]) == 0x55);
    return std::string(buffer, length < sizeof(buffer) ? length : 0);
}

int main() {
    // ---- a float as text
    CHECK(float_text(0) == "0" && float_text(-0.f) == "0" && float_text(1) == "1" && float_text(-1) == "-1");
    CHECK(float_text(123456.7f) == "123456.7" && float_text(1e6f) == "1000000" && float_text(1e7f) == "1e7");
    CHECK(float_text(0.0001f) == "0.0001" && float_text(0.00001f) == "1e-5" && float_text(-0.5f) == "-0.5");
    CHECK(float_text(9.9999999f) == "10" && float_text(0.99999999f) == "1" && float_text(99999996.f) == "1e8");
    CHECK(float_text(std::numeric_limits<float>::quiet_NaN()) == "nan");
    CHECK(float_text(std::numeric_limits<float>::infinity()) == "inf" && float_text(-std::numeric_limits<float>::infinity()) == "-inf");
    // the largest and the smallest: the 7th digit is the arithmetic's of a float, and may be one off
    CHECK(float_text(std::numeric_limits<float>::max()).starts_with("3.40282") && float_text(std::numeric_limits<float>::max()).ends_with("e38"));
    CHECK(float_text(std::numeric_limits<float>::lowest()).starts_with("-3.40282"));
    CHECK(float_text(std::numeric_limits<float>::min()).starts_with("1.17549") && float_text(std::numeric_limits<float>::min()).ends_with("e-38"));
    CHECK(float_text(std::numeric_limits<float>::denorm_min()).starts_with("1.4012") && float_text(std::numeric_limits<float>::denorm_min()).ends_with("e-45"));

    // and back: every float comes back to 7 digits, whatever its bits
    int round_trips = 0;
    float worst = 0;
    for (int i = 0; i < 2'000'000; i++) {
        const uint32_t bits = random32();
        float value;
        std::memcpy(&value, &bits, sizeof(value));
        const std::string text = float_text(value);
        float back = 0;
        if (std::isnan(value)) {
            CHECK(text == "nan" && !text_to_float(text.c_str(), back));
            continue;
        }
        if (std::isinf(value) || std::fabs(value) > 3.4028e38f) {       // or one whose 7 digits are beyond the largest
            CHECK(!text_to_float(text.c_str(), back));      // "inf" is no number that a host can set
            continue;
        }
        const bool ok = text_to_float(text.c_str(), back);
        // the smallest numbers have fewer digits than 7 to begin with
        const float tolerance = std::fabs(value) * 2e-6f + 3 * std::numeric_limits<float>::denorm_min();
        const float error = std::fabs(back - value);
        if (!ok || !(error <= tolerance)) {
            CHECK(!"a float does not come back from its text");
            std::printf("    %a as %s comes back as %a\n", static_cast<double>(value), text.c_str(), static_cast<double>(back));
            break;
        }
        if (value != 0 && std::fabs(value) > 1e-30f && error / std::fabs(value) > worst) worst = error / std::fabs(value);
        // the library reads the same number from it
        const float library = std::strtof(text.c_str(), nullptr);
        if (!(std::fabs(library - value) <= tolerance)) {
            CHECK(!"the text of a float is another number");
            std::printf("    %a as %s is %a\n", static_cast<double>(value), text.c_str(), static_cast<double>(library));
            break;
        }
        round_trips++;
    }
    std::printf("%d floats to text and back, %.2g off at the most\n", round_trips, static_cast<double>(worst));

    // ---- text as a float
    const auto parsed = [](const char* text, float expected) {
        float value = -12345;
        return text_to_float(text, value) && std::fabs(value - expected) <= std::fabs(expected) * 1e-6f;
    };
    CHECK(parsed("0", 0) && parsed("-0", 0) && parsed("+5", 5) && parsed("5.", 5) && parsed(".5", .5f) && parsed("-.5e1", -5));
    CHECK(parsed("1e3", 1000) && parsed("1E3", 1000) && parsed("1e+3", 1000) && parsed("1e-3", .001f) && parsed("12.5  ", 12.5f));
    CHECK(parsed("00012", 12) && parsed("0.000000000000000000000000000000000000000000001e45", 1));
    CHECK(parsed("1e-60", 0) && parsed("0e99", 0) && parsed("0.0000000001e10", 1));
    for (const char* text : {"", " ", "-", "+", ".", "e5", "1e", "1e+", "1e-", "1.2.3", "1 2", " 1", "1x", "0x10", "--1", "1e5.0", "nan", "inf", "-inf", "1,5", "1e5e5"}) {
        float value = -12345;
        CHECK(!text_to_float(text, value));
        CHECK(value == -12345);                 // and what was there stays
    }
    {   // a number that is too large is one that no variable can take: not the infinity that the arithmetic makes of it
        float value = -12345;
        CHECK(!text_to_float("1e39", value) && !text_to_float("-1e39", value) && !text_to_float("1e999999999999", value));
        CHECK(!text_to_float("99999999999999999999999999999999999999999999999999", value));
        CHECK(value == -12345);
        CHECK(text_to_float("3.4e38", value) && value > 3.39e38f && std::isfinite(value));
        // digits whose value is beyond a float, also when the exponent brings it back, and exponents of more than 4 digits
        CHECK(!text_to_float("100000000000000000000000000000000000000000000000000e-50", value) && !text_to_float("1e-999999999999", value));
    }

    // ---- a reply and its room
    {
        char buffer[16];
        std::memset(buffer, 0x55, sizeof(buffer));
        TextOut out(buffer, 8);
        CHECK(out.length() == 0 && out.room() == 7 && out.text()[0] == 0);
        out.put("abc");
        out.put('d');
        CHECK(out.length() == 4 && out.room() == 3 && std::strcmp(out.text(), "abcd") == 0);
        out.put("efghij");                      // what does not fit is dropped
        CHECK(out.length() == 7 && out.room() == 0 && std::strcmp(out.text(), "abcdefg") == 0);
        out.put('x');
        out.put_number(static_cast<int64_t>(123));
        out.put_number(1.5f);
        const uint8_t bytes[] = {0xAB};
        out.put_hex(bytes, 1);
        CHECK(std::strcmp(out.text(), "abcdefg") == 0 && static_cast<unsigned char>(buffer[8]) == 0x55);
        out.clear();
        CHECK(out.length() == 0 && out.room() == 7 && out.text()[0] == 0);
        out.put_number(std::numeric_limits<int64_t>::min());        // 20 characters, of which 7 fit
        CHECK(std::strcmp(out.text(), "-922337") == 0);
    }
    {
        char buffer[64];
        TextOut out(buffer, sizeof(buffer));
        out.put_number(std::numeric_limits<int64_t>::min());
        out.put(' ');
        out.put_number(std::numeric_limits<int64_t>::max());
        CHECK(std::strcmp(out.text(), "-9223372036854775808 9223372036854775807") == 0);
        out.clear();
        const uint8_t bytes[] = {0x00, 0x0f, 0xa5, 0xff};
        out.put_hex(bytes, sizeof(bytes));
        out.put("abc", 2);
        CHECK(std::strcmp(out.text(), "000fa5ffab") == 0);
    }
    {   // the smallest one: room for the 0 only
        char buffer[4] = {0x55, 0x55, 0x55, 0x55};
        TextOut out(buffer, 1);
        out.put("abc");
        out.put_number(static_cast<int64_t>(5));
        CHECK(out.length() == 0 && buffer[0] == 0 && buffer[1] == 0x55);
    }

    // ---- variables
    CHECK(variable("kp") == "1.5" && variable("kpx") == "3" && variable("count") == "7" && variable("fixed") == "-3");
    CHECK(variable("kp=2.25") == "kp set 2.25" && gain == 2.25f && sets == 1);
    CHECK(variable("kp=-1e-3") == "kp set -1e-3" && std::fabs(gain + .001f) < 1e-9f);
    CHECK(variable("count=-12") == "count set -12" && counter == -12);
    CHECK(variable("count=9223372036854775807") == "count set 9223372036854775807" && counter == std::numeric_limits<int64_t>::max());
    sets = 0;
    gain = 1.5f;
    counter = 7;
    // what is no number, or one that does not fit, sets nothing
    for (const char* request : {"kp=", "kp=abc", "kp=1.5x", "kp==1", "kp= 1", "kp=1e39", "kp=nan", "kp=inf", "count=", "count=1.5", "count=abc", "count=12 ",
                                "count=9223372036854775808", "count=0x10", "count=+5", "kpx=1", "fixed=1"}) {
        const std::string reply = variable(request);
        const std::string name(request, std::strchr(request, '=') - request);
        CHECK(reply == name + " error");
        if (reply != name + " error") std::printf("    %s: %s\n", request, reply.c_str());
    }
    CHECK(sets == 0 && gain == 1.5f && counter == 7);
    // names that are not there: also the beginning of one, and one with something behind it
    for (const char* request : {"", "k", "kpy", "kp ", " kp", "KP", "=", "=5", "count2", "coun=1"}) CHECK(variable(request, false).empty());
    CHECK(sets == 0);
    {   // a value longer than the reply's room
        char buffer[16];
        TextOut out(buffer, sizeof(buffer));
        CHECK(text_variable_request(variables, "kp=0000000000000000000000000000000001", out) && gain == 1);
        CHECK(std::strcmp(out.text(), "kp set 00000000") == 0);
        gain = 1.5f;
    }

    // ---- hex
    CHECK(hex_digit('0') == 0 && hex_digit('9') == 9 && hex_digit('a') == 10 && hex_digit('F') == 15);
    for (int c = -128; c < 256; c++) {
        const char ch = static_cast<char>(c);
        const bool is_hex = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
        CHECK((hex_digit(ch) >= 0) == is_hex && hex_digit(ch) < 16);
    }
    {
        uint32_t value = 5;
        const char* p = "1aB,";
        CHECK(parse_hex(p, value) && value == 0x1ab && *p == ',');
        p = ",12";
        CHECK(!parse_hex(p, value) && value == 0 && *p == ',');
        p = "";
        CHECK(!parse_hex(p, value));
        p = "123456789abc";                     // more than 32 bits: the last 8 digits
        CHECK(parse_hex(p, value) && value == 0x56789abc && *p == 0);
        uint8_t bytes[4] = {0x55, 0x55, 0x55, 0x55};
        CHECK(parse_hex_bytes("0aFf", bytes, 4) == 2 && bytes[0] == 0x0a && bytes[1] == 0xff && bytes[2] == 0x55);
        CHECK(parse_hex_bytes("0a1", bytes, 4) == 1 && parse_hex_bytes("", bytes, 4) == 0 && parse_hex_bytes("g0", bytes, 4) == 0);
        CHECK(parse_hex_bytes("0102030405060708", bytes, 3) == 3 && bytes[2] == 3 && bytes[3] == 0x55);
        CHECK(parse_hex_bytes("0g", bytes, 4) == 0);
    }

    // ---- gdb packets
    for (uint32_t i = 0; i < Memory::size; i++) Memory::bytes[i] = static_cast<uint8_t>(i + 1);
    CHECK(gdb("$m20000000,4") == "01020304" && gdb("$m2000003c,4") == "3d3e3f40");
    CHECK(gdb("$m2000003e,4") == "3f40");                   // where the memory ends
    CHECK(gdb("$m20000040,4") == "E14" && gdb("$m1fffffff,1") == "E14" && gdb("$m0,4") == "E14" && gdb("$mffffffff,ffffffff") == "E14");
    CHECK(gdb("$m20000000,0").empty());
    CHECK(gdb("$m20000000,40").size() == 128);
    // a reply with less room than was asked for: as much as fits, in whole bytes, and in
    // multiples of 4 characters when it is more than a packet
    CHECK(gdb("$m20000000,40", 9) == "01020304" && gdb("$m20000000,40", 8) == "010203" && gdb("$m20000000,40", 2).empty() && gdb("$m20000000,40", 1).empty());
    CHECK(gdb("$m20000000,40", 80).size() == 76 && gdb("$m20000000,21", 1000).size() == 64);
    CHECK(gdb("$m20000000,10000").size() == 128 && gdb("$m20000000,ffffffff").size() == 128);
    // packets that are none
    Memory::reads = Memory::writes = 0;
    for (const char* request : {"$", "$m", "$m,", "$m20000000", "$m20000000,", "$m,4", "$mxyz,4", "$m20000000;4", "$M", "$M20000000", "$M20000000,1", "$M20000000,1;00",
                                "$M,1:00", "$M20000000,:00", "$x", "$q", "$qRcm", "$qRcmd", "$qSupported", "$?", "$Z0,0,0"}) {
        CHECK(gdb(request).empty());
    }
    CHECK(Memory::reads == 0 && Memory::writes == 0);

    CHECK(gdb("$M20000000,2:aabb") == "OK" && Memory::bytes[0] == 0xaa && Memory::bytes[1] == 0xbb && Memory::bytes[2] == 3);
    CHECK(gdb("$M2000003f,1:cc") == "OK" && Memory::bytes[63] == 0xcc);
    CHECK(gdb("$M2000003f,2:ddee") == "E14" && gdb("$M30000000,1:00") == "E14");
    Memory::writes = 0;
    // not the number of bytes that it says: nothing is written
    CHECK(gdb("$M20000000,2:aa") == "E01" && gdb("$M20000000,1:aabb") == "E01" && gdb("$M20000000,2:aabg") == "E01" && gdb("$M20000000,1:") == "E01");
    CHECK(gdb("$M20000000,101:00") == "E01" && gdb("$M20000000,ffffffff:00") == "E01");
    CHECK(Memory::writes == 0);
    CHECK(gdb("$M20000000,0:") == "E14" || gdb("$M20000000,0:") == "OK");      // nothing to write: either way no harm
    {   // the most that one packet can write
        std::string request = "$M20000000,100:";
        for (int i = 0; i < 256; i++) request += "11";
        CHECK(gdb(request) == "E14" && Memory::bytes[5] == 0x11 && Memory::bytes[63] == 0x11);    // 64 bytes of it are memory
        CHECK(gdb("$M20000000,101:" + std::string(514, '2')) == "E01" && Memory::bytes[5] == 0x11);
    }

    CHECK(gdb("$g") == std::string(136, '0') && gdb("$g", 10) == std::string(9, '0'));
    CHECK(gdb("$c") == "OK" && gdb("$b") == "OK" && gdb("$y") == "continued");
    CHECK(gdb("$qRcmd," + hex("kp")) == hex("reply to kp\n") && monitor_request == "kp");
    CHECK(gdb("$qRcmd,") == hex("reply to \n") && monitor_request.empty());
    CHECK(gdb("$qRcmd,6b7") == hex("reply to k\n"));        // half a byte at the end is dropped
    CHECK(gdb("$qRcmd," + hex(std::string(100, 'a'))) == hex("reply to " + std::string(63, 'a') + "\n") && monitor_request == std::string(63, 'a'));
    CHECK(gdb("$qRcmd," + hex("long")) == hex(std::string(119, 'x')));     // the newline is what did not fit
    CHECK(gdb("$qRcmd," + hex("kp"), 11) == hex("reply"));

    // ---- calibration requests
    {
        Data data;
        CHECK(calibration("kp", data, true, false).empty() && calibration("cal_", data, true, false).empty() && calibration("cal_saves", data, true, false).empty());
        CHECK(calibration("", data, true, false).empty() && calibration("CAL_SAVE", data, true, false).empty());
        for (const char* request : {"cal_save", "cal_load", "cal_erase"}) CHECK(calibration(request, data, false) == "the motor is on");
        CHECK(Store::loads == 0 && Store::saves == 0 && Store::erases == 0 && data.value == 0);
        CHECK(calibration("cal_load", data, true) == "ok" && data.value == 42 && Store::loads == 1);
        Store::has = false;
        data.value = 5;
        CHECK(calibration("cal_load", data, true) == "no calibration" && data.value == 5);
        CHECK(calibration("cal_save", data, true) == "ok" && Store::saves == 1 && data.value == 5);
        CHECK(calibration("cal_erase", data, true) == "ok" && Store::erases == 1 && data.value == 0);      // and what the firmware works with is none
        data.value = 5;
        Store::result = CalibrationResult::FLASH_ERROR;
        CHECK(calibration("cal_save", data, true) == "flash error" && calibration("cal_erase", data, true) == "flash error" && data.value == 5);
        Store::result = CalibrationResult::VERIFY_ERROR;
        CHECK(calibration("cal_save", data, true) == "verify error" && calibration("cal_erase", data, true) == "verify error" && data.value == 5);
        CHECK(calibration_request_time_us("cal_save") == 100'000 && calibration_request_time_us("cal_erase") == 100'000);
        CHECK(calibration_request_time_us("cal_load") == 0 && calibration_request_time_us("kp") == 0 && calibration_request_time_us("") == 0);
    }

    std::printf("text api: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
