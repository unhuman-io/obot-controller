// Host test of loops.h, system.h and basic_config.h: what the fast loop and
// the main loop hand to their policies and to each other, and in which order
#include <cstdint>
#include <cstdio>
#include <vector>
#include "basic_config.h"
#include "system.h"

static int checks, failures;
#define CHECK(condition) \
    do { \
        checks++; \
        if (!(condition)) { \
            failures++; \
            std::printf("line %d: %s\n", __LINE__, #condition); \
        } \
    } while (0)

enum Step { FAST_SENSE,
            FAST_CONTROL,
            FAST_OUTPUT,
            FAST_FEEDBACK,
            MAIN_SENSE,
            MAIN_CONTROL };
static std::vector<Step> steps;

struct Measurement {
    int reading;
};
struct FastSensors {
    Measurement update() {
        steps.push_back(FAST_SENSE);
        return {++readings};
    }
    template <typename Output>
    void feedback(const Output& output) {
        steps.push_back(FAST_FEEDBACK);
        fed_back = output.voltage;
    }
    int readings = 100;
    float fed_back = 0;
};
struct Controller {
    struct Command {
        float current;
    };
    struct Output {
        float voltage;
        int measured;
    };
    Output update(const Command& command, const Measurement& measured) {
        steps.push_back(FAST_CONTROL);
        last_command = command.current;
        return {2 * command.current, measured.reading};
    }
    float last_command = -1;
};
struct Stage {
    void update(const Controller::Output& output, const Measurement& measured) {
        steps.push_back(FAST_OUTPUT);
        voltage = output.voltage;
        reading = measured.reading;
    }
    float voltage = 0;
    int reading = 0;
};
// One that looks at the fast loop's status, as the motor board's does
struct MainSensors {
    template <typename FastLoopStatus>
    float update(const FastLoopStatus& fast_loop) {
        steps.push_back(MAIN_SENSE);
        return fast_loop.measured.reading + .5f;
    }
};
struct MainController {
    template <typename Status>
    typename Status::ExpectedCommand update(const Status& s) {
        steps.push_back(MAIN_CONTROL);
        seen_reading = s.fast_loop.measured.reading;
        seen_voltage = s.fast_loop.controller.voltage;
        seen_sensor = s.sensors;
        return {{next}};
    }
    float next = 0, seen_voltage = 0, seen_sensor = 0;
    int seen_reading = 0;
};

struct TestConfig : BasicDefaultConfig {
    constexpr TestConfig() {
        fast_loop_frequency = 50'000;
        main_loop_frequency = 5'000;
    }
    using FastLoopSensorPolicy = FastSensors;
    using FastLoopControllerType = Controller;
    using FastLoopOutputPolicy = Stage;
    using MainLoopSensorPolicy = MainSensors;
    using MainLoopControllerPolicy = MainController;
};
using Tested = System<BasicConfig<TestConfig{}>>;
static_assert(BasicConfig<TestConfig{}>::fast_loop_frequency == 50'000 && BasicConfig<TestConfig{}>::main_loop_frequency == 5'000);
static_assert(BasicConfig<>::fast_loop_frequency == 100'000 && BasicConfig<>::main_loop_frequency == 10'000);

// The defaults: policies that do nothing, which is what a project starts from
using Default = System<BasicConfig<>>;

int main() {
    auto& fast = Tested::fast_loop;
    auto& main_loop = Tested::main_loop;

    // before the main loop has run the command is all zero
    fast.update();
    CHECK((steps == std::vector<Step>{FAST_SENSE, FAST_CONTROL, FAST_OUTPUT, FAST_FEEDBACK}));
    CHECK(fast.controller.last_command == 0 && fast.output.voltage == 0 && fast.output.reading == 101 && fast.count == 1);
    CHECK(fast.get_status().measured.reading == 101 && fast.get_status().controller.measured == 101);

    // the main loop sees the fast loop's last status, its sensors too, and its command is the fast loop's next
    steps.clear();
    main_loop.controller.next = 3;
    main_loop.update();
    CHECK((steps == std::vector<Step>{MAIN_SENSE, MAIN_CONTROL}));
    CHECK(main_loop.controller.seen_reading == 101 && main_loop.controller.seen_voltage == 0 && main_loop.controller.seen_sensor == 101.5f);
    CHECK(main_loop.status.fast_loop.measured.reading == 101 && main_loop.status.sensors == 101.5f && main_loop.get_command().foc.current == 3);
    steps.clear();
    fast.update();
    CHECK((steps == std::vector<Step>{FAST_SENSE, FAST_CONTROL, FAST_OUTPUT, FAST_FEEDBACK}));
    CHECK(fast.controller.last_command == 3 && fast.output.voltage == 6 && fast.output.reading == 102 && fast.sensors.fed_back == 6 && fast.count == 2);

    // several fast loops for one of the main loop: the same command, and the status of the last
    for (int i = 0; i < 10; i++) fast.update();
    CHECK(fast.count == 12 && fast.controller.last_command == 3);
    main_loop.controller.next = -1;
    main_loop.update();
    CHECK(main_loop.controller.seen_reading == 112 && main_loop.controller.seen_voltage == 6 && main_loop.controller.seen_sensor == 112.5f);
    fast.update();
    CHECK(fast.controller.last_command == -1 && fast.output.voltage == -2);

    // a main loop that runs twice without a fast loop in between sees the same status again
    main_loop.update();
    main_loop.update();
    CHECK(main_loop.controller.seen_reading == 113);

    // the defaults
    Default::fast_loop.update();
    Default::main_loop.update();
    Default::main_loop.update();
    CHECK(Default::fast_loop.count == 1 && Default::fast_loop.controller.kp == 3 && Default::main_loop.controller.count == 2);
    CHECK(Default::main_loop.get_command().foc.iq == 0 && Default::fast_loop.get_status().measured == 0);

    std::printf("loops: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
