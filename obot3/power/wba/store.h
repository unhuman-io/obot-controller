#pragma once
// What survives power off: one small record (power.store) in the last page of
// the flash, which ST's linker script keeps free of code. Written with the
// radio stopped by the caller: the flash and the radio do not share time well.
#include <cstddef>
#include <cstdint>
import power.store;
import power.wba_flash;

inline uint32_t store_address() { return flash_end() - flash_page_size; }

inline bool store_read(uint8_t* data, std::size_t length) {
    return store_unpack(reinterpret_cast<const uint8_t*>(store_address()), data, length);
}

// True if the record is in the flash afterwards, read back
inline bool store_write(const uint8_t* data, std::size_t length) {
    static uint8_t record[store_record_max];
    uint8_t stored[store_data_max];
    const std::size_t size = store_pack(data, length, record);
    if (size == 0) return false;
    flash_unlock();
    uint32_t result = flash_erase_page(store_address());
    for (std::size_t k = 0; result == 0 && k < size; k += flash_word_size) result = flash_program_word(store_address() + k, record + k);
    flash_lock();
    flash_cache_reset();        // what was read from this page before is not what is there now
    if (result != 0 || !store_read(stored, length)) return false;
    for (std::size_t k = 0; k < length; k++) {
        if (stored[k] != data[k]) return false;
    }
    return true;
}
