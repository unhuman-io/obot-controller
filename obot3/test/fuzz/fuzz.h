#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

// For the fuzz tests: what the input is read with, and what ends a run that
// broke one of the code's promises. The sanitizers end it for a memory error
// or undefined behavior.
#define REQUIRE(condition) \
    do { \
        if (!(condition)) { \
            std::fprintf(stderr, "%s:%d: not true: %s\n", __FILE__, __LINE__, #condition); \
            __builtin_trap(); \
        } \
    } while (0)

// The input, taken piece by piece. Past its end everything is 0.
class FuzzInput {
 public:
    FuzzInput(const uint8_t* data, size_t size) :
        data_(data),
        size_(size) {}
    bool empty() const { return size_ == 0; }
    size_t left() const { return size_; }
    uint8_t byte() {
        if (size_ == 0) return 0;
        size_--;
        return *data_++;
    }
    uint16_t word() {
        const uint16_t low = byte();
        return low | byte() << 8;
    }
    uint32_t dword() {
        const uint32_t low = word();
        return low | static_cast<uint32_t>(word()) << 16;
    }
    // up to length bytes: as many as are left
    size_t bytes(uint8_t* to, size_t length) {
        const size_t n = length < size_ ? length : size_;
        if (n != 0) std::memcpy(to, data_, n);
        data_ += n;
        size_ -= n;
        return n;
    }

 private:
    const uint8_t* data_;
    size_t size_;
};
