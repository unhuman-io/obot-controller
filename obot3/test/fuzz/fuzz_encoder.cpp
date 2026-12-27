// Fuzz test of encoder/ichaus.cppm and control/recorder.h: any frames from an
// encoder, and any settings of the recorder from a host
#include "fuzz.h"
#include "control/recorder.h"
import encoder.ichaus;

// An encoder that answers with the input
struct IO {
    static inline FuzzInput* input;
    static inline int waited_ms;
    static void transfer(const uint8_t* out, uint8_t* in, int length) {
        REQUIRE(length >= 1 && length <= 11);
        uint8_t sent[11];
        std::memcpy(sent, out, length);         // reads all of it
        if (in != nullptr) {
            for (int i = 0; i < length; i++) in[i] = input->byte();
        }
    }
    static void delay_ms(int ms) {
        REQUIRE(ms >= 0 && ms <= 1000);
        waited_ms += ms;
    }
};

template <IcHausType type>
static void positions(FuzzInput& input) {
    IcHausPosition<type> position;
    int32_t sum = 0;
    uint32_t frames = 0, good = 0;
    for (int n = input.byte(); n > 0 && !input.empty(); n--) {
        // each on the heap with its own length, so that a byte beyond the frame is found
        uint8_t* frame = new uint8_t[IcHausPosition<type>::frame_length];
        input.bytes(frame, IcHausPosition<type>::frame_length);
        if (input.byte() & 1) frame[0] = IcHausPosition<type>::opcode;
        const uint32_t bad_before = position.bad_in_a_row;
        const int32_t difference = position.update(frame);
        delete[] frame;
        frames++;
        // a step is within half a turn, and a frame that was not taken is none
        REQUIRE(difference >= -(1 << 23) && difference < (1 << 23));
        if (position.bad_in_a_row != 0) {
            REQUIRE(difference == 0 && position.bad_in_a_row == bad_before + 1);
        } else {
            good++;
            sum += difference;
            // the steps add up to where the encoder says it is
            REQUIRE(position.started && (static_cast<uint32_t>(sum) & 0xFFFFFF) == position.last);
        }
        REQUIRE(position.raw < (1u << 24) && position.last < (1u << 24));
    }
    REQUIRE(position.crc_errors == frames - good);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    FuzzInput input(data, size);
    IO::input = &input;
    IO::waited_ms = 0;
    switch (input.byte() % 5) {
        case 0: positions<IcHausType::PZ>(input); break;
        case 1: positions<IcHausType::MU>(input); break;
        case 2: IcHausRegisters<IcHausType::PZ, IO>::init(input.byte() & 1 ? IcHausDisk::PZ03S : IcHausDisk::DEFAULT); break;
        case 3: IcHausRegisters<IcHausType::MU, IO>::init(); break;
        default: {
            // The recorder: a config as a host writes it into memory, and addresses that are either a word of the test's or not readable
            static Recorder recorder;
            static uint32_t words[4];
            Recorder::Config& c = recorder.config;
            c.channels = input.dword();
            c.decimation = input.dword();
            c.samples = input.dword();
            c.lead = input.dword() % 64;
            c.on_trigger = input.byte() & 1;
            if (input.byte() & 1) {                 // mostly numbers that may work
                c.channels %= 12;
                c.decimation %= 8;
                c.samples %= 20000;
            }
            for (auto& address : c.address) address = reinterpret_cast<Recorder::Word*>(input.byte() & 3 ? &words[input.byte() & 3] : nullptr);
            const bool started = recorder.start([](const volatile void* p) { return p != nullptr; });
            if (started) {
                REQUIRE(c.channels >= 1 && c.channels <= Recorder::channels_max && c.decimation >= 1 && c.samples >= 1 && c.samples * c.channels <= Recorder::words);
                if (input.byte() & 1) recorder.config = {};         // the host writes it again while it runs
                recorder.trigger();
                const uint32_t steps = input.dword() % 200000;
                for (uint32_t i = 0; i < steps && recorder.active(); i++) {
                    words[0] = i;
                    recorder.step();
                }
                REQUIRE(recorder.count <= Recorder::words);
            } else {
                REQUIRE(recorder.state == Recorder::IDLE);
            }
            recorder.stop();
            Excitation excitation;
            excitation.config = {input.dword(), input.dword(), input.dword()};
            uint32_t bits;
            bits = input.dword();
            std::memcpy(&excitation.config.amplitude, &bits, 4);
            bits = input.dword();
            std::memcpy(&excitation.config.offset, &bits, 4);
            excitation.start();
            for (int i = 0; i < 100; i++) {
                const float value = excitation.step();
                REQUIRE(value >= -Excitation::amplitude_max && value <= Excitation::amplitude_max);
            }
            break;
        }
    }
    IO::input = nullptr;
    return 0;
}
