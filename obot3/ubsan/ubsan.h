#pragma once
#include <cstdint>

// What the undefined behavior sanitizer found while the firmware ran, for a
// build with -fsanitize=undefined (the cmake presets llvm-ubsan and gcc-ubsan,
// see obot3/test/README.md). The compiler puts a check in front of every
// operation that can be undefined: a shift by too much, a signed overflow, an
// index beyond its array, a misaligned or null pointer, a float that doesn't
// fit its integer and so on. A check that fails calls a handler of
// ubsan_handlers.cpp, which notes it here, and the firmware goes on: the text
// api request "ubsan" lists what was noted, and the system test of the board
// wants that list to be empty.
//
// A place in the code is listed once, with the number of times it was hit.
// This file has nothing of the target in it: test/test_ubsan_runtime.cpp
// runs it on the host.

// As the compiler lays it out in front of every check's data
struct UbsanLocation {
    const char* file;
    uint32_t line;
    uint32_t column;
};

enum class UbsanKind : uint8_t {
    TYPE_MISMATCH,          // a null, misaligned or too small object
    ALIGNMENT_ASSUMPTION,
    ADD_OVERFLOW,
    SUB_OVERFLOW,
    MUL_OVERFLOW,
    NEGATE_OVERFLOW,
    DIVREM_OVERFLOW,        // by zero, or the most negative number by -1
    SHIFT_OUT_OF_BOUNDS,
    OUT_OF_BOUNDS,
    UNREACHABLE,
    MISSING_RETURN,
    VLA_BOUND,
    FLOAT_CAST_OVERFLOW,
    INVALID_VALUE,          // a bool or an enum with a value that it does not have
    IMPLICIT_CONVERSION,
    INVALID_BUILTIN,
    FUNCTION_TYPE_MISMATCH,
    NONNULL_RETURN,
    NONNULL_ARG,
    POINTER_OVERFLOW,
    OTHER,
};

constexpr const char* ubsan_kind_name(UbsanKind kind) {
    constexpr const char* names[] = {
        "null, misaligned or too small object", "alignment assumption", "signed overflow in +", "signed overflow in -",
        "signed overflow in *", "overflow in a negation", "division by zero or overflow", "shift out of bounds",
        "index out of bounds", "unreachable code reached", "function without a return value", "array length not positive",
        "float does not fit its integer", "value that its type does not have", "implicit conversion changes the value",
        "invalid argument of a builtin", "call through a pointer of another type", "null returned from a nonnull function",
        "null for a nonnull argument", "pointer overflow", "other"};
    return names[static_cast<uint8_t>(kind) < sizeof(names) / sizeof(names[0]) ? static_cast<uint8_t>(kind) : sizeof(names) / sizeof(names[0]) - 1];
}

struct UbsanLog {
    static constexpr uint32_t sites_max = 24;
    struct Site {
        const UbsanLocation* location;
        UbsanKind kind;
        uint32_t count;
    };
    Site site[sites_max];
    uint32_t sites;         // of site[] in use
    uint32_t total;         // all hits, also those of the places that had no room
    uint32_t dropped;       // places that had no room

    // From any context, with nothing else of this running: the handlers switch the interrupts off around it
    constexpr void note(UbsanKind kind, const UbsanLocation* location) {
        total++;
        for (uint32_t i = 0; i < sites; i++) {
            if (site[i].location == location && site[i].kind == kind) {
                site[i].count++;
                return;
            }
        }
        if (sites < sites_max) site[sites++] = {location, kind, 1};
        else dropped++;
    }
    constexpr void clear() { *this = {}; }
};

// The file's name without its directories
constexpr const char* ubsan_file_name(const char* path) {
    const char* name = path;
    for (const char* p = path; *p != 0; p++) {
        if (*p == '/' || *p == '\\') name = p + 1;
    }
    return name;
}

// The list as text, into anything with put(const char*) and put_number(int64_t), like the TextOut of text_api.h:
//   <hits> hits at <places> places
//   <file>:<line>:<column> <kind> x<hits>
// A place that does not fit any more is left out as a whole, and the first line still counts it.
template <typename Out>
void ubsan_report(const UbsanLog& log, Out& out) {
    out.put_number(static_cast<int64_t>(log.total));
    out.put(" hits at ");
    out.put_number(static_cast<int64_t>(log.sites) + log.dropped);
    out.put(" places");
    for (uint32_t i = 0; i < log.sites; i++) {
        const UbsanLog::Site& s = log.site[i];
        const char* const file = s.location != nullptr && s.location->file != nullptr ? ubsan_file_name(s.location->file) : "?";
        const char* const kind = ubsan_kind_name(s.kind);
        uint32_t needed = 40;       // the numbers and what is between them
        for (const char* p = file; *p != 0; p++) needed++;
        for (const char* p = kind; *p != 0; p++) needed++;
        if (out.room() < needed) break;
        out.put("\n");
        out.put(file);
        out.put(":");
        out.put_number(static_cast<int64_t>(s.location != nullptr ? s.location->line : 0));
        out.put(":");
        out.put_number(static_cast<int64_t>(s.location != nullptr ? s.location->column : 0));
        out.put(" ");
        out.put(kind);
        out.put(" x");
        out.put_number(static_cast<int64_t>(s.count));
    }
}

#if OBOT3_UBSAN
extern UbsanLog ubsan_log;
// For the text api: the list, and "ubsan=0" empties it
template <typename Out>
void ubsan_text(Out& out) { ubsan_report(ubsan_log, out); }
void ubsan_clear();
// One hit on purpose, for the test of the handlers on the board: a shift by `by` bits, which is undefined from 32 on.
// Not inlined and with the count from memory, so that it is the check that finds it and not the compiler
[[gnu::noinline]] inline uint32_t ubsan_self_test(uint32_t by) {
    volatile uint32_t count = by;
    return 1u << count;
}
#else
template <typename Out>
void ubsan_text(Out& out) { out.put("off"); }
inline void ubsan_clear() {}
inline uint32_t ubsan_self_test(uint32_t) { return 0; }
#endif
