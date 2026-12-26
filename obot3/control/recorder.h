#pragma once
#include <atomic>
#include <cstdint>

// A recorder at the rate of the loop that steps it, and a test signal that
// runs with it: for the spectra and the identification of a motor.
//
// It records words of memory by their addresses, so every static variable can
// be a channel. The host sets it up and reads the buffer as memory, over the
// gdb requests of text_api.h.

struct Recorder {
    using Word = const volatile uint32_t __attribute__((may_alias));
    enum State : uint32_t {
        IDLE    = 0,
        WAITING = 1,            // for its trigger
        RUNNING = 2,
        DONE    = 3,               // and the buffer is full
    };
    static constexpr uint32_t words = 16384, channels_max = 8;

    struct Config {
        uint32_t channels = 0;
        uint32_t decimation = 0;            // one of so many steps is recorded. All of this is 0 at first: the buffer is in the bss
        uint32_t samples = 0;               // of all the channels
        uint32_t lead = 0;                  // steps before the first one, with the test signal on
        uint32_t on_trigger = 0;            // 1: trigger() starts it, 0: at once
        Word* address[channels_max] = {};
    };

    Config config{};
    volatile uint32_t state = IDLE;
    volatile uint32_t count = 0;            // samples so far
    uint32_t buffer[words] = {};          // sample after sample

    // false: it does not fit, or there is no such memory
    template <typename Readable>
    bool start(Readable readable) {
        state = IDLE;
        std::atomic_signal_fence(std::memory_order_seq_cst);
        const Config& c = config;
        if (c.channels == 0 || c.channels > channels_max || c.decimation == 0 || c.samples == 0 || c.samples > words / c.channels) return false;
        for (uint32_t i = 0; i < c.channels; i++) {
            if (!readable(c.address[i])) return false;
        }
        run_ = c;               // what was checked: the host can write the config again while this runs
        count = 0;
        at_ = 0;
        wait_ = c.lead;
        std::atomic_signal_fence(std::memory_order_seq_cst);        // the loop is an interrupt: all of it before the state
        state = c.on_trigger ? WAITING : RUNNING;
        return true;
    }
    void stop() { state = IDLE; }
    void trigger() {
        if (state == WAITING) state = RUNNING;
    }
    bool running() const { return state == RUNNING; }
    bool active() const { return state == RUNNING || state == WAITING; }      // the channels have to be up to date for the trigger too

    // The loop's, with the channels up to date
    void step() {
        if (state != RUNNING) return;
        if (wait_ > 0) {
            wait_ = wait_ - 1;
            return;
        }
        wait_ = run_.decimation - 1;
        uint32_t at = at_;
        for (uint32_t i = 0; i < run_.channels; i++) buffer[at++] = *run_.address[i];
        at_ = at;
        count = count + 1;
        if (count >= run_.samples) state = DONE;
    }

 private:
    uint32_t at_ = 0, wait_ = 0;
    Config run_{};              // the config of the recording that runs
};

// The test signal: +-amplitude around the offset. It is on for as long as the
// recorder runs.
struct Excitation {
    enum Axis : uint32_t {
        NONE = 0,
        I_D  = 1,                // A, on top of the controllers' commands
        I_Q  = 2,
        V_Q  = 3,                // V
    };
    enum Shape : uint32_t {
        PRBS   = 0,               // pseudo random, the 32767 bits of x^15 + x^14 + 1, the same ones every time
        SQUARE = 1,             // from + to - and back
    };
    struct Config {
        uint32_t axis = NONE;
        uint32_t shape = PRBS;
        uint32_t hold = 1;      // steps for every bit
        float amplitude = 0;
        float offset = 0;
    };
    static constexpr float amplitude_max = 12;
    Config config{};

    void start() {
        bits_ = 1;
        left_ = 0;
        high_ = false;
    }
    float step() {
        if (left_ == 0) {
            left_ = config.hold > 0 ? config.hold : 1;
            if (config.shape == SQUARE) {
                high_ = !high_;
            } else {
                const uint32_t bit = (bits_ >> 14 ^ bits_ >> 13) & 1;
                bits_ = (bits_ << 1 | bit) & 0x7fff;
                high_ = bit != 0;
            }
        }
        left_ = left_ - 1;
        const float value = config.offset + (high_ ? config.amplitude : -config.amplitude);
        // a nan is none
        return value > amplitude_max ? amplitude_max : value < -amplitude_max ? -amplitude_max
                                                   : value == value           ? value
                                                                              : 0;
    }

 private:
    uint32_t bits_ = 1, left_ = 0;
    bool high_ = false;
};
