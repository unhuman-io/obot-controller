#pragma once
#include <cstdint>

// The temperature sensor of the motor board, on I2C1 (PA15, PB9) at 100 kHz. A
// task of the background reads it once a second; it waits in the scheduler, and
// a bus that hangs costs 3 ms of waiting.
//
//   MAX31875   boards MR0 and R3, R4
//   MAX31889   boards MR1 and MR2

enum class BoardTemperatureSensor : uint8_t { NONE,
                                              MAX31875,
                                              MAX31889 };

constexpr float max31875_temperature(uint8_t high, uint8_t low) {       // in its extended format, 1/16 deg C in the upper 13 bits
    return (static_cast<int16_t>(high << 8 | low) >> 3) * (1.f / 16);
}
constexpr float max31889_temperature(uint8_t high, uint8_t low) { return static_cast<int16_t>(high << 8 | low) * .005f; }
static_assert(max31875_temperature(0x0C, 0x80) == 25 && max31875_temperature(0xFF, 0x80) == -1);
static_assert(max31889_temperature(0x13, 0x88) > 24.99f && max31889_temperature(0x13, 0x88) < 25.01f && max31889_temperature(0xFF, 0x38) < -.99f);

inline volatile float board_temperature = 0;                // deg C
inline volatile bool board_temperature_ok = false;          // the last reading came
inline volatile uint32_t board_temperature_errors = 0;

struct BoardI2C {
    static constexpr uint32_t timing = 15u << I2C_TIMINGR_PRESC_Pos | 12u << I2C_TIMINGR_SCLDEL_Pos | 2u << I2C_TIMINGR_SDADEL_Pos |
                                       42u << I2C_TIMINGR_SCLH_Pos | 53u << I2C_TIMINGR_SCLL_Pos;      // from 170 MHz, 94 ns a step
    static inline uint32_t begin;
    static bool too_late() { return get_clock() - begin > CPU_FREQUENCY_HZ / 1000 * 3; }
    static bool has(uint32_t flags) { return (I2C1->ISR & flags) != 0; }
    static bool can_write() { return has(I2C_ISR_TXIS | I2C_ISR_NACKF | I2C_ISR_STOPF) || too_late(); }
    static bool can_read() { return has(I2C_ISR_RXNE | I2C_ISR_NACKF | I2C_ISR_STOPF) || too_late(); }
    static bool ended() { return has(I2C_ISR_STOPF | I2C_ISR_TC) || too_late(); }
    // length bytes, and a stop if so. After a transfer without one the bus is still held, and
    // this begins with a repeated start. After a stop the port is off and on again: nothing is
    // left of the last one
    static void start(uint8_t address, uint32_t length, bool read, bool stop) {
        if (!has(I2C_ISR_TC)) {
            I2C1->CR1 = 0;
            while (I2C1->CR1 & I2C_CR1_PE);     // off for 3 cycles of its clock at the least: each read is more than one
            (void)I2C1->CR1;
            (void)I2C1->CR1;
            I2C1->TIMINGR = timing;
            I2C1->CR1 = I2C_CR1_PE;
        }
        begin = get_clock();
        I2C1->CR2 = address << 1 | (read ? I2C_CR2_RD_WRN : 0) | length << I2C_CR2_NBYTES_Pos | (stop ? I2C_CR2_AUTOEND : 0) | I2C_CR2_START;
    }
};

struct BoardI2CTransfer {
    uint8_t write_length, read_length;      // one of them is 0
    uint8_t data[3];
    bool stop = true;
};
// What is sent in every round. The MAX31875's settings every time, so that it has them after a loss of its supply too
constexpr BoardI2CTransfer max31875_transfers[] = {{3, 0, {1, 0x00, 0xE6}}, {1, 0, {0}}, {0, 2, {}}};
constexpr BoardI2CTransfer max31889_transfers[] = {{1, 0, {8}, false}, {0, 2, {}}, {2, 0, {0x14, 1}}};         // the fifo, and the next conversion
// Its fifo has to be read with a repeated start. After a stop both bytes were the upper one,
// and the temperature went in steps of 1.28 deg C.
// The first round, and the one after an error: an empty fifo, so that what comes out of it is always the last conversion
constexpr BoardI2CTransfer max31889_first[] = {{2, 0, {0x0A, 0x10}}, {2, 0, {0x14, 1}}};

template <BoardTemperatureSensor sensor>
GlobalTask<void, 5, 160> board_temperature_task(CycleScheduler& sched) {
    if constexpr (sensor != BoardTemperatureSensor::NONE) {
        constexpr bool is_max31889 = sensor == BoardTemperatureSensor::MAX31889;
        constexpr uint8_t address = is_max31889 ? 0x50 : 0x48;
        static uint8_t received[2];
        bool first = true;
        while (true) {
            co_await sched.async_delay_us(1'000'000);
            bool good = true;
            const bool flush = is_max31889 && first;
            for (int t = 0; t < (flush ? 2 : 3) && good; t++) {
                const BoardI2CTransfer& transfer = flush ? max31889_first[t] : is_max31889 ? max31889_transfers[t]
                                                                                           : max31875_transfers[t];
                const bool read = transfer.read_length != 0;
                const uint32_t length = read ? transfer.read_length : transfer.write_length;
                BoardI2C::start(address, length, read, transfer.stop);
                for (uint32_t i = 0; i < length && good; i++) {
                    if (read) {
                        co_await sched.when(BoardI2C::can_read);
                        if (BoardI2C::has(I2C_ISR_RXNE)) received[i] = I2C1->RXDR;
                        else good = false;
                    } else {
                        co_await sched.when(BoardI2C::can_write);
                        if (BoardI2C::has(I2C_ISR_TXIS)) I2C1->TXDR = transfer.data[i];
                        else good = false;
                    }
                }
                co_await sched.when(BoardI2C::ended);
                if (!BoardI2C::has(transfer.stop ? I2C_ISR_STOPF : I2C_ISR_TC) || BoardI2C::has(I2C_ISR_NACKF)) good = false;
            }
            I2C1->CR1 = 0;
            if (good && !first) {       // the first has no conversion before it
                board_temperature = is_max31889 ? max31889_temperature(received[0], received[1]) : max31875_temperature(received[0], received[1]);
            }
            if (!good) board_temperature_errors = board_temperature_errors + 1;
            board_temperature_ok = good && !first;
            first = !good;              // after an error nobody knows what is in the sensor
        }
    }
    co_return;
}
