// Host test of ubsan/: the list that the firmware keeps of what its undefined
// behavior sanitizer found, its text, and the handlers that the compiler calls
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include "text_api.h"
#include "ubsan/ubsan.h"

static int checks, failures;
#define CHECK(condition) \
    do { \
        checks++; \
        if (!(condition)) { \
            failures++; \
            std::printf("line %d: %s\n", __LINE__, #condition); \
        } \
    } while (0)

// As the compiler calls them
extern "C" {
void __ubsan_handle_shift_out_of_bounds(const void* data, uintptr_t lhs, uintptr_t rhs);
void __ubsan_handle_add_overflow(const void* data, uintptr_t lhs, uintptr_t rhs);
void __ubsan_handle_add_overflow_abort(const void* data, uintptr_t lhs, uintptr_t rhs);
void __ubsan_handle_type_mismatch_v1(const void* data, uintptr_t pointer);
void __ubsan_handle_out_of_bounds(const void* data, uintptr_t index);
void __ubsan_handle_nonnull_return_v1(const void* data, const void* location);
void __ubsan_handle_invalid_builtin(const void* data);
}

static std::string report(uint32_t capacity = 1000) {
    static char buffer[1000];
    TextOut out(buffer, capacity);
    ubsan_text(out);
    return buffer;
}

// The data of a check: the place, and behind it what the handlers here do not read
struct CheckData {
    UbsanLocation location;
    const void* more[3];
};

int main() {
    static_assert(ubsan_file_name("a/b/c.cpp")[0] == 'c' && ubsan_file_name("c.cpp")[0] == 'c' && ubsan_file_name("a\\b.h")[0] == 'b' && ubsan_file_name("a/")[0] == 0);
    for (int kind = 0; kind < 256; kind++) CHECK(ubsan_kind_name(static_cast<UbsanKind>(kind))[0] != 0);
    CHECK(std::strcmp(ubsan_kind_name(UbsanKind::OTHER), "other") == 0 && std::strcmp(ubsan_kind_name(static_cast<UbsanKind>(200)), "other") == 0);
    CHECK(std::strcmp(ubsan_kind_name(UbsanKind::POINTER_OVERFLOW), "pointer overflow") == 0);

    CHECK(report() == "0 hits at 0 places" && ubsan_log.total == 0);

    static const CheckData shift = {{"/home/ci/obot3/control/foc.cppm", 57, 21}, {}}, add = {{"motor_board.cpp", 300, 9}, {}};
    __ubsan_handle_shift_out_of_bounds(&shift, 1, 32);
    CHECK(report() == "1 hits at 1 places\nfoc.cppm:57:21 shift out of bounds x1");
    // the same place again is the same line, another place or another kind of that place a new one
    for (int i = 0; i < 1000; i++) __ubsan_handle_shift_out_of_bounds(&shift, 1, 33);
    __ubsan_handle_add_overflow(&add, 1, 2);
    __ubsan_handle_add_overflow_abort(&add, 1, 2);
    __ubsan_handle_out_of_bounds(&add, 9);
    CHECK(report() == "1004 hits at 3 places\nfoc.cppm:57:21 shift out of bounds x1001\nmotor_board.cpp:300:9 signed overflow in + x2\nmotor_board.cpp:300:9 index out of bounds x1");
    // the place of this one is its second argument
    static const UbsanLocation attribute = {"attribute.h", 1, 1}, returned = {"returns.cpp", 12, 3};
    __ubsan_handle_nonnull_return_v1(&attribute, &returned);
    __ubsan_handle_invalid_builtin(&add);
    __ubsan_handle_type_mismatch_v1(nullptr, 0);            // without a place: listed all the same
    CHECK(report().ends_with(
        "\nreturns.cpp:12:3 null returned from a nonnull function x1\nmotor_board.cpp:300:9 invalid argument of a builtin x1\n"
        "?:0:0 null, misaligned or too small object x1"));
    CHECK(ubsan_log.sites == 6 && ubsan_log.total == 1007 && ubsan_log.dropped == 0);

    // a reply with less room: whole lines, and the first one says how many there are
    CHECK(report(60) == "1007 hits at 6 places");
    CHECK(report(100) == "1007 hits at 6 places\nfoc.cppm:57:21 shift out of bounds x1001");
    CHECK(report(8) == "1007 hi");

    ubsan_clear();
    CHECK(report() == "0 hits at 0 places" && ubsan_log.sites == 0);

    // more places than the list holds: the first ones stay, and the rest are counted
    static CheckData many[UbsanLog::sites_max + 10];
    for (auto& data : many) {
        data.location = {"many.cpp", static_cast<uint32_t>(&data - many), 1};
        __ubsan_handle_type_mismatch_v1(&data, 0);
    }
    for (auto& data : many) __ubsan_handle_type_mismatch_v1(&data, 0);
    CHECK(ubsan_log.sites == UbsanLog::sites_max && ubsan_log.dropped == 20 && ubsan_log.total == 2 * (UbsanLog::sites_max + 10));
    CHECK(ubsan_log.site[0].count == 2 && ubsan_log.site[UbsanLog::sites_max - 1].count == 2 && ubsan_log.site[UbsanLog::sites_max - 1].location == &many[UbsanLog::sites_max - 1].location);
    CHECK(report().starts_with("68 hits at 44 places\nmany.cpp:0:1 null, misaligned or too small object x2\n"));
    CHECK(report().size() < 1000 && report(1000).ends_with(" x2"));
    ubsan_clear();

    // The one that the firmware makes on purpose. This file is not built with a sanitizer that
    // would call the handlers here, so only that it does not hang
    (void)ubsan_self_test(3);

    std::printf("ubsan runtime: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
