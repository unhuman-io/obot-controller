module;
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "stm32wbaxx.h"

export module power.wba_flash;

export {
// The flash of an STM32WBA5x, in the manner of motorlib's device.flash:
// erase a page, program a word of 16 bytes. Both wait for the operation and
// return the error flags of the status register, and flash_not_done if it
// did not end: 0 if all is well. A flash that is still locked takes neither
// and raises no flag: read back what was written, after flash_cache_reset().
//
// The radio must be off meanwhile (the caller's business): the processor
// stalls while the flash is busy, and the link layer's timing with it.
inline constexpr uint32_t flash_base = FLASH_BASE;
inline constexpr uint32_t flash_page_size = 0x2000;
inline constexpr std::size_t flash_word_size = 16;
inline constexpr uint32_t flash_error_mask = FLASH_NSSR_OPERR | FLASH_NSSR_PROGERR | FLASH_NSSR_WRPERR | FLASH_NSSR_PGAERR | FLASH_NSSR_SIZERR |
                                             FLASH_NSSR_PGSERR | FLASH_NSSR_OPTWERR;
inline constexpr uint32_t flash_not_done = FLASH_NSSR_BSY;
static_assert((flash_error_mask & flash_not_done) == 0);

// From the size the processor reports
inline uint32_t flash_end() { return flash_base + FLASH_SIZE; }

inline void flash_unlock() {
    if (FLASH->NSCR1 & FLASH_NSCR1_LOCK) {
        FLASH->NSKEYR = 0x45670123;
        FLASH->NSKEYR = 0xCDEF89AB;
    }
}
inline void flash_lock() { FLASH->NSCR1 = FLASH->NSCR1 | FLASH_NSCR1_LOCK; }

// Waits for the operation under way (an erase takes a few ms; this gives up
// after some seconds) and returns its result, the flags cleared
inline uint32_t flash_result() {
    uint32_t tries = 0;
    while ((FLASH->NSSR & (FLASH_NSSR_BSY | FLASH_NSSR_WDW)) && tries < 20'000'000) tries = tries + 1;
    const uint32_t status = FLASH->NSSR;
    FLASH->NSSR = status & (flash_error_mask | FLASH_NSSR_EOP);
    return (status & flash_error_mask) | (status & (FLASH_NSSR_BSY | FLASH_NSSR_WDW) ? flash_not_done : 0);
}

// The processor's instruction cache also keeps what was read from the flash
// as data, through an erase and a program: emptied here, so that what is read
// next is what is in the flash. (ST's own code that stores things does the same.)
inline void flash_cache_reset() {
    if (!(ICACHE->CR & ICACHE_CR_EN)) return;
    ICACHE->CR = ICACHE->CR | ICACHE_CR_CACHEINV;
    for (uint32_t tries = 0; (ICACHE->SR & ICACHE_SR_BUSYF) && tries < 1'000'000; tries = tries + 1) {}
    ICACHE->FCR = ICACHE_FCR_CBSYENDF;
}

// The page that holds address
inline uint32_t flash_erase_page(uint32_t address) {
    const uint32_t page = (address - flash_base) / flash_page_size;
    uint32_t result = flash_result();       // nothing under way, flags of earlier operations cleared
    if (result & flash_not_done) return result;
    FLASH->NSCR1 = (FLASH->NSCR1 & ~(FLASH_NSCR1_PNB | FLASH_NSCR1_PG)) | page << FLASH_NSCR1_PNB_Pos | FLASH_NSCR1_PER | FLASH_NSCR1_STRT;
    result = flash_result();
    FLASH->NSCR1 = FLASH->NSCR1 & ~(FLASH_NSCR1_PNB | FLASH_NSCR1_PER);
    return result;
}

// 16 bytes at an address that is a multiple of 16, in a page that was erased.
// The four words have to follow each other without anything between: no interrupts meanwhile.
// (Not inline: ST's header has the functions for the interrupt mask for one file at a time.)
uint32_t flash_program_word(uint32_t address, const uint8_t* bytes) {
    uint32_t words[4];
    std::memcpy(words, bytes, sizeof words);
    uint32_t result = flash_result();
    if (result & flash_not_done) return result;
    FLASH->NSCR1 = FLASH->NSCR1 | FLASH_NSCR1_PG;
    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    volatile uint32_t* to = reinterpret_cast<volatile uint32_t*>(address);
    for (int k = 0; k < 4; k++) to[k] = words[k];
    __set_PRIMASK(primask);
    result = flash_result();
    FLASH->NSCR1 = FLASH->NSCR1 & ~FLASH_NSCR1_PG;
    return result;
}
}
