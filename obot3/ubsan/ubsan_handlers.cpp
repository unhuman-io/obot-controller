// The handlers that a build with -fsanitize=undefined calls where a check
// fails, see ubsan.h: they note the place and return, where the compiler lets
// them. Their names and arguments are those of compiler-rt's and libubsan's
// handlers, which gcc and clang share; only the place is looked at, which
// comes first in the data of every one of them.
//
// Not compiled with the sanitizer itself.
#include <cstdint>
#include "ubsan.h"

constinit UbsanLog ubsan_log{};

namespace {
#if defined(__arm__)
inline uint32_t interrupts_off() {
    uint32_t state;
    __asm__ volatile("mrs %0, primask\ncpsid i" : "=r"(state) : : "memory");
    return state;
}
inline void interrupts_restore(uint32_t state) { __asm__ volatile("msr primask, %0" : : "r"(state) : "memory"); }
#else
inline uint32_t interrupts_off() { return 0; }
inline void interrupts_restore(uint32_t) {}
#endif

void note(UbsanKind kind, const void* data) {
    const uint32_t state = interrupts_off();
    ubsan_log.note(kind, static_cast<const UbsanLocation*>(data));
    interrupts_restore(state);
}

// After the two that the compiler does not let return. Whatever runs here
// stops: the loop that it was in, or the background and with it the watchdog,
// and then the board starts again and has lost this list. The system test
// notices the new start.
[[noreturn]] void stop(UbsanKind kind, const void* data) {
    note(kind, data);
    while (true) {}
}
}   // namespace

void ubsan_clear() {
    const uint32_t state = interrupts_off();
    ubsan_log.clear();
    interrupts_restore(state);
}

using Value = uintptr_t;
extern "C" {
#define HANDLER(name, kind, ...) \
    void __ubsan_handle_##name(const void* data __VA_OPT__(, ) __VA_ARGS__) { note(UbsanKind::kind, data); } \
    void __ubsan_handle_##name##_abort(const void* data __VA_OPT__(, ) __VA_ARGS__) { note(UbsanKind::kind, data); }
HANDLER(type_mismatch_v1, TYPE_MISMATCH, Value)
HANDLER(alignment_assumption, ALIGNMENT_ASSUMPTION, Value, Value, Value)
HANDLER(add_overflow, ADD_OVERFLOW, Value, Value)
HANDLER(sub_overflow, SUB_OVERFLOW, Value, Value)
HANDLER(mul_overflow, MUL_OVERFLOW, Value, Value)
HANDLER(negate_overflow, NEGATE_OVERFLOW, Value)
HANDLER(divrem_overflow, DIVREM_OVERFLOW, Value, Value)
HANDLER(shift_out_of_bounds, SHIFT_OUT_OF_BOUNDS, Value, Value)
HANDLER(out_of_bounds, OUT_OF_BOUNDS, Value)
HANDLER(local_out_of_bounds, OUT_OF_BOUNDS)
HANDLER(vla_bound_not_positive, VLA_BOUND, Value)
HANDLER(float_cast_overflow, FLOAT_CAST_OVERFLOW, Value)
HANDLER(load_invalid_value, INVALID_VALUE, Value)
HANDLER(implicit_conversion, IMPLICIT_CONVERSION, Value, Value)
HANDLER(invalid_builtin, INVALID_BUILTIN)
HANDLER(function_type_mismatch, FUNCTION_TYPE_MISMATCH, Value)
HANDLER(nonnull_arg, NONNULL_ARG)
HANDLER(nullability_arg, NONNULL_ARG)
HANDLER(pointer_overflow, POINTER_OVERFLOW, Value, Value)
#undef HANDLER
// The place is the second argument of these: the first is where the attribute is
void __ubsan_handle_nonnull_return_v1(const void*, const void* location) { note(UbsanKind::NONNULL_RETURN, location); }
void __ubsan_handle_nonnull_return_v1_abort(const void*, const void* location) { note(UbsanKind::NONNULL_RETURN, location); }
void __ubsan_handle_nullability_return_v1(const void*, const void* location) { note(UbsanKind::NONNULL_RETURN, location); }
void __ubsan_handle_nullability_return_v1_abort(const void*, const void* location) { note(UbsanKind::NONNULL_RETURN, location); }
[[noreturn]] void __ubsan_handle_builtin_unreachable(const void* data) { stop(UbsanKind::UNREACHABLE, data); }
[[noreturn]] void __ubsan_handle_missing_return(const void* data) { stop(UbsanKind::MISSING_RETURN, data); }
}
