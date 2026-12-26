// Host test of recorder.h: what is recorded and when, and the test signal
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include "recorder.h"

static int checks, failures;
#define CHECK(x) \
    do { \
        checks++; \
        if (!(x)) { \
            failures++; \
            std::printf("line %d: %s\n", __LINE__, #x); \
        } \
    } while (0)

static Recorder recorder;
static uint32_t counter;
static float value;

int main() {
    const auto all = [](const volatile void*) { return true; };
    auto& c = recorder.config;

    // what does not fit does not start
    CHECK(!recorder.start(all));
    c.channels = 2;
    c.samples = 10;
    c.address[0] = reinterpret_cast<Recorder::Word*>(&counter);
    c.address[1] = reinterpret_cast<Recorder::Word*>(&value);
    c.decimation = 0;
    CHECK(!recorder.start(all));
    c.decimation = 1;
    c.samples = Recorder::words / 2 + 1;
    CHECK(!recorder.start(all));
    c.samples = 0xffffffff;
    CHECK(!recorder.start(all));
    c.samples = 10;
    c.channels = 9;
    CHECK(!recorder.start(all));
    c.channels = 2;
    CHECK(!recorder.start([](const volatile void* p) { return p != &value; }));
    CHECK(recorder.state == Recorder::IDLE);

    // the lead, the decimation, and a trigger
    for (uint32_t lead : {0u, 7u}) {
        for (uint32_t decimation : {1u, 5u}) {
            for (uint32_t on_trigger : {0u, 1u}) {
                c.lead = lead;
                c.decimation = decimation;
                c.on_trigger = on_trigger;
                CHECK(recorder.start(all));
                counter = 0;
                if (on_trigger) {
                    for (int i = 0; i < 20; i++) recorder.step();
                    CHECK(recorder.count == 0 && recorder.state == Recorder::WAITING);
                    recorder.trigger();
                }
                for (; counter < 100; counter++) {
                    value = .5f * counter;
                    recorder.step();
                }
                CHECK(recorder.state == Recorder::DONE && recorder.count == 10);
                for (uint32_t n = 0; n < 10; n++) {
                    float recorded;
                    std::memcpy(&recorded, &recorder.buffer[2 * n + 1], 4);
                    CHECK(recorder.buffer[2 * n] == lead + n * decimation && recorded == .5f * (lead + n * decimation));
                }
            }
        }
    }
    // the whole buffer, and not a word more
    c = {.channels = 1, .decimation = 1, .samples = Recorder::words, .address = {reinterpret_cast<Recorder::Word*>(&counter)}};
    CHECK(recorder.start(all));
    for (counter = 0; counter < Recorder::words + 100; counter++) recorder.step();
    CHECK(recorder.buffer[0] == 0 && recorder.buffer[Recorder::words - 1] == Recorder::words - 1 && recorder.count == Recorder::words);

    // a config that is written while it runs is for the next start: this one ends where it was to end
    c = {.channels = 8, .decimation = 1, .samples = Recorder::words / 8};
    for (auto& address : c.address) address = reinterpret_cast<Recorder::Word*>(&counter);
    CHECK(recorder.start(all));
    for (counter = 0; counter < 100; counter++) recorder.step();
    c = {.channels = 1, .decimation = 1, .samples = Recorder::words, .address = {nullptr}};
    for (; counter < Recorder::words + 100; counter++) recorder.step();
    CHECK(recorder.state == Recorder::DONE && recorder.count == Recorder::words / 8 && recorder.buffer[Recorder::words - 1] == Recorder::words / 8 - 1);

    // waiting for its trigger it is active, so that the first sample is one of then
    c.on_trigger = 1;
    CHECK(recorder.start(all) && recorder.active() && !recorder.running());
    recorder.trigger();
    CHECK(recorder.active() && recorder.running());
    recorder.stop();
    CHECK(!recorder.active());

    // the pseudo random bits: as many of one as of the other, and no repetition before their end
    Excitation e;
    e.config = {.axis = Excitation::I_Q, .hold = 1, .amplitude = 2, .offset = 1};
    e.start();
    static float s[2 * 32767];
    for (float& x : s) x = e.step();
    double sum = 0, correlation = 0, period = 0;
    for (int i = 0; i < 32767; i++) {
        sum += s[i] - 1;
        correlation += (s[i] - 1) * (s[i + 1000] - 1);
        period += std::fabs(s[i] - s[i + 32767]);
        CHECK(s[i] == 3 || s[i] == -1);
    }
    CHECK(std::fabs(sum) == 2 && std::fabs(correlation) == 4 && period == 0);
    // held, and the square
    e.config.hold = 3;
    e.config.shape = Excitation::SQUARE;
    e.start();
    for (int i = 0; i < 30; i++) CHECK(e.step() == (i / 3 % 2 == 0 ? 3 : -1));
    // limits
    e.config.amplitude = 100;
    e.start();
    CHECK(e.step() == Excitation::amplitude_max);
    e.config.amplitude = NAN;
    CHECK(e.step() == 0);

    std::printf("recorder: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
