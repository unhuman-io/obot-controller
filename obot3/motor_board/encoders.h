#pragma once
// The motor encoders of the motor board (motor_board.h), each with
//   cpr, rollover      counts per turn, and where the position wraps
//   absolute           the count says the rotor's angle after a power up, so a stored electrical zero holds
//   pins(init)         its pins, at compile time
//   init()             at the start, before the interrupts. False: it is not there
//   start(), next()    the first reading, and then in every fast loop the counts of the reading
//                      that was started the last time, with another one started. The fast
//                      loop never waits for it, and the position is 20 us old
//   fault()            the position can not be relied on
//   last_reading(to)   the last frame as it came, and in the last byte 1 if it was not taken

// The iC-Haus ones on SPI3: 8 bit frames at pclk / 16 = 10.6 MHz by DMA1
// channels 1 and 2. A frame with the position takes 4 us.
template <IcHausType type, char port, int pin, IcHausDisk disk = IcHausDisk::DEFAULT>
struct IcHausEncoder {
    using Bus = SPIBus<3, 1, 2>;
    using Position = IcHausPosition<type>;
    static constexpr int32_t cpr = Position::cpr, rollover = Position::cpr;
    static constexpr bool absolute = true;
    static constexpr uint32_t bad_max = 50;                 // frames in a row, 1 ms

    static const SPIChip& chip() {
        static const SPIChip c = {
            .cr1 = SPI_CR1_MSTR | SPI_CR1_SSI | SPI_CR1_SSM | SPI_CR1_SPE | 3 << SPI_CR1_BR_Pos,
            .cr2 = 7 << SPI_CR2_DS_Pos | SPI_CR2_FRXTH,
            .cs_port = port == 'D' ? GPIOD : GPIOC,
            .cs_pin = pin,
            .request_rx = DMA_REQUEST_SPI3_RX,
            .request_tx = DMA_REQUEST_SPI3_TX,
        };
        return c;
    }
    // The wheels' encoder is on single ended wires: medium drive strength is
    // enough for the clock, with less ringing than very high
    static consteval void pins(GPIOInit& init) {
        if constexpr (port == 'D') {
            alternate(init.c[10], "spi3 clk");
            alternate(init.c[11], "spi3 hido");
            init.c[11].pullupd = GPIOPullUpD::PULL_UP;     // an open wire reads as ones, and not as what is next to it
            alternate(init.c[12], "spi3 hodi");
            chip_select(init.d[pin]);
        } else {                                            // the motor_9 board
            alternate(init.b[3], "spi3 clk");
            alternate(init.b[4], "spi3 hido");
            init.b[4].pullupd = GPIOPullUpD::PULL_UP;
            alternate(init.b[5], "spi3 hodi");
            chip_select(init.c[pin]);
        }
    }

    struct IO {
        static void transfer(const uint8_t* out, uint8_t* in, int length) {
            Bus::start(chip(), out, in, length);
            Bus::finish();
            const uint32_t start = get_clock();
            while (get_clock() - start < CPU_FREQUENCY_HZ / 1'000'000);     // chip select high in between
        }
        static void delay_ms(int ms) {
            for (; ms > 0; ms--) {
                const uint32_t start = get_clock();
                while (get_clock() - start < CPU_FREQUENCY_HZ / 1000);
                watchdog_kick();
            }
        }
    };
    static bool init() {
        // After a power on it needs some ms before it takes a setting
        bool ok = false;
        for (int i = 0; i < 10 && !ok; i++) {
            if (i > 0) IO::delay_ms(10);
            ok = IcHausRegisters<type, IO>::init(disk);
        }
        IO::delay_ms(2);
        return ok;
    }

    void start() { Bus::start(chip(), command, frame, Position::frame_length); }
    // The next frame is on its way before anything is done with the last one
    int32_t next() {
        Bus::finish();
        for (int i = 0; i < 5; i++) last_frame[i] = frame[i];
        start();
        return position.update(last_frame);
    }
    void last_reading(uint32_t (&to)[2]) const {
        std::memcpy(to, last_frame, 5);
        to[1] = (to[1] & 0xff) | (position.bad_in_a_row != 0 ? 1u << 24 : 0);
    }
    bool fault() const { return position.bad_in_a_row > bad_max; }

    static constexpr uint8_t command[8] = {Position::opcode};
    uint8_t frame[8] = {}, last_frame[5] = {};
    Position position{};

 private:
    template <typename Pin, std::size_t N>
    static consteval void alternate(Pin& p, const char (&function)[N]) {
        p.mode = GPIOMode::ALTERNATE;
        p.speed = GPIOSpeed::MEDIUM;
        p.af = GPIOAF::AF6;
        p.pullupd = GPIOPullUpD::NO_PULL;
        p.function = function;
    }
    template <typename Pin>
    static consteval void chip_select(Pin& p) {
        p.mode = GPIOMode::OUTPUT;
        p.speed = GPIOSpeed::MEDIUM;
        p.bsrr = GPIOSet::SET;
        p.function = "spi3 cs motor encoder";
    }
};

// A quadrature encoder on TIM2 (PA0, PA1). It counts from where it is at the start.
template <int32_t counts>
struct QuadratureEncoder {
    static constexpr int32_t cpr = counts, rollover = (1 << 23) / counts * counts;      // whole turns: the electrical angle goes on over it
    static constexpr bool absolute = false;
    static consteval void pins(GPIOInit& init) {
        for (auto* pin : {&init.a[0], &init.a[1]}) {
            pin->mode = GPIOMode::ALTERNATE;
            pin->af = GPIOAF::AF1;
            pin->pullupd = GPIOPullUpD::PULL_DOWN;
            pin->function = "tim2 quadrature encoder";
        }
        init.d[2].mode = GPIOMode::OUTPUT;      // the chip select of an encoder on spi3, not used: parked high
        init.d[2].bsrr = GPIOSet::SET;
        init.d[2].function = "spi3 cs";
    }
    static bool init() {
        TIM2->SMCR = 3;
        TIM2->CCMR1 = 1 << TIM_CCMR1_CC1S_Pos | 1 << TIM_CCMR1_CC2S_Pos | 1 << TIM_CCMR1_IC1F_Pos | 1 << TIM_CCMR1_IC2F_Pos;
        TIM2->CCER = TIM_CCER_CC1E | TIM_CCER_CC2E;
        TIM2->ARR = 0xFFFFFFFF;
        TIM2->CR1 = TIM_CR1_CEN;
        return true;
    }
    void start() {}
    int32_t next() {
        const uint32_t now = TIM2->CNT;
        const int32_t difference = now - last;
        last = now;
        return difference;
    }
    static bool fault() { return false; }
    static void last_reading(uint32_t (&)[2]) {}
    uint32_t last = 0;
};
