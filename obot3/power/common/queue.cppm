module;
#include <cstddef>
#include <cstdint>

export module power.queue;

export {
// Bytes from an interrupt to the background, or the other way: one of each.
// A power of two long; a byte that does not fit is dropped.
template <std::size_t size>
struct ByteQueue {
    static_assert((size & (size - 1)) == 0);
    volatile uint8_t data[size];
    volatile uint32_t head = 0, tail = 0;
    bool put(uint8_t byte) {
        const uint32_t h = head;
        if (h - tail >= size) return false;
        data[h % size] = byte;
        head = h + 1;
        return true;
    }
    bool get(uint8_t& byte) {
        const uint32_t t = tail;
        if (t == head) return false;
        byte = data[t % size];
        tail = t + 1;
        return true;
    }
    bool empty() const { return tail == head; }
};
}
