// The supervisor, and the motor that it starts: the rotor's angle comes from
// an encoder whose zero is found, or known from before
#include <cmath>
#include <cstdint>
#include <cstdio>
#include "../motorlib/motor_messages/motor_messages.h"
import control.supervisor;

static int checks, failures;
#define CHECK(condition) \
    do { \
        checks++; \
        if (!(condition)) { \
            failures++; \
            std::printf("line %d: %s\n", __LINE__, #condition); \
        } \
    } while (0)

constexpr float dt = 1e-4f;
constexpr SupervisorParam param = {
    .bus_voltage_min = 20,
    .bus_voltage_max = 50,
    .zero_time = .1f,
    .align_current = 5,
    .align_time = .2f,
    .host_timeout = .05f,
};

struct Rig {
    Supervisor<param, dt> supervisor;
    SupervisorInput in{.driver_ready = true, .bus_voltage = 40};
    obot::MotorCommand host{};
    uint32_t count = 0;
    obot::MotorCommand out{};
    void send(uint8_t mode, float velocity = 0) {
        host = {};
        host.mode_desired = mode;
        host.velocity_desired = velocity;
        host.host_timestamp = ++count;
    }
    // resend: the host repeats its command every ms
    void run(float seconds, bool resend = true) {
        const int steps = std::lround(seconds / dt);
        for (int i = 0; i < steps; i++) {
            if (resend && i % 10 == 0) count++;
            out = supervisor.update(host, count, in);
        }
    }
    int mode() const { return out.mode_desired; }
};

int main() {
    {   // the start, with a host that already wants the motor to turn
        Rig r;
        r.send(obot::VELOCITY, 3);
        r.in.bus_voltage = 0;
        r.in.driver_ready = false;
        r.run(1);
        CHECK(r.mode() == obot::OPEN && r.supervisor.error().driver_not_enabled && r.supervisor.error().fault);
        r.in.bus_voltage = 40;
        r.run(.1f);
        CHECK(r.mode() == obot::OPEN);              // the gate driver has no settings yet
        r.in.driver_ready = true;
        r.run(.05f);
        CHECK(r.mode() == obot::VOLTAGE && r.out.voltage.voltage_desired == 0 && !r.supervisor.error().fault);
        r.run(.1f);
        CHECK(r.mode() == obot::PHASE_LOCK && r.out.current_desired > 4 && r.out.current_desired < 5);      // on its ramp
        r.run(.01f);
        CHECK(r.mode() == obot::PHASE_LOCK && r.out.current_desired == 5 && !r.supervisor.aligned);
        r.run(.2f);
        CHECK(r.supervisor.aligned && r.mode() == obot::VELOCITY && r.out.velocity_desired == 3 && r.supervisor.error().all == 0);
    }
    {   // a known zero: the motor isn't moved
        Rig r;
        r.in.zero_known = true;
        r.send(obot::CURRENT);
        for (int i = 0; i < 3000; i++) {
            r.run(dt);
            CHECK(r.mode() != obot::PHASE_LOCK);
        }
        CHECK(r.mode() == obot::CURRENT);
        // unless it is asked for, which waits for an open motor
        r.supervisor.align_request = true;
        r.run(.1f);
        CHECK(r.mode() == obot::CURRENT);
        r.send(obot::OPEN);
        r.run(.1f);
        CHECK(r.mode() == obot::PHASE_LOCK);
        r.run(.2f);
        CHECK(r.mode() == obot::OPEN && r.supervisor.aligned && !r.supervisor.align_request);
    }
    // every fault: off, until it is cleared, and then without another alignment
    struct {
        const char* name;
        void (*set)(SupervisorInput&, bool);
        uint32_t bit;
    } const faults[] = {
        {"low", [](SupervisorInput& in, bool on) { in.bus_voltage = on ? 10 : 40; }, ERROR_MASK_BUS_VOLTAGE_LOW},
        {"high", [](SupervisorInput& in, bool on) { in.bus_voltage = on ? 55 : 40; }, ERROR_MASK_BUS_VOLTAGE_HIGH},
        {"driver", [](SupervisorInput& in, bool on) { in.driver_fault = on; }, ERROR_MASK_DRIVER_FAULT},
        {"driver off", [](SupervisorInput& in, bool on) { in.driver_ready = !on; }, ERROR_MASK_DRIVER_NOT_ENABLED},
        {"encoder", [](SupervisorInput& in, bool on) { in.encoder_fault = on; }, ERROR_MASK_MOTOR_ENCODER},
        {"overcurrent", [](SupervisorInput& in, bool on) { in.overcurrent = on; }, ERROR_MASK_MOTOR_OVERCURRENT},
    };
    for (const auto& f : faults) {
        Rig r;
        r.send(obot::VELOCITY, 3);
        r.run(1);
        r.in.zero_known = true;         // as the board has it after the alignment
        CHECK(r.mode() == obot::VELOCITY);
        f.set(r.in, true);
        r.run(dt);
        CHECK(r.mode() == obot::OPEN && r.supervisor.error().fault && (r.supervisor.error().all & f.bit));
        CHECK(r.supervisor.fault_phase == SupervisorPhase::RUN && r.supervisor.fault_ticks > 6000);
        f.set(r.in, false);
        r.run(1);
        CHECK(r.mode() == obot::OPEN && r.supervisor.error().fault);        // it is gone, and still the host's to clear
        // cleared while it is still there: no way back
        f.set(r.in, true);
        r.supervisor.driver_clear_request = false;
        r.send(obot::CLEAR_FAULTS);
        r.run(dt, false);
        CHECK(r.supervisor.driver_clear_request);
        r.send(obot::VELOCITY, 3);
        r.run(.1f);
        CHECK(r.mode() == obot::OPEN && r.supervisor.error().fault);
        f.set(r.in, false);
        r.send(obot::CLEAR_FAULTS);
        r.run(dt, false);
        CHECK(r.mode() == obot::OPEN);
        r.send(obot::VELOCITY, 2);
        r.run(.01f);
        CHECK(r.mode() == obot::VELOCITY && !r.supervisor.error().fault);
    }
    {   // something that didn't start is not cleared away
        Rig r;
        r.in.init_failure = true;
        r.run(1);
        r.send(obot::CLEAR_FAULTS);
        r.run(1, false);
        CHECK(r.mode() == obot::OPEN && r.supervisor.error().init_failure && r.supervisor.error().fault);
    }
    {   // a host that stops: braked, no fault, and on with the next command
        Rig r;
        r.in.zero_known = true;
        r.send(obot::VELOCITY, 3);
        r.run(1);
        r.run(.04f, false);
        CHECK(r.mode() == obot::VELOCITY);
        r.run(.02f, false);
        CHECK(r.mode() == obot::DAMPED && r.supervisor.error().sequence && !r.supervisor.error().fault);
        r.run(dt);
        CHECK(r.mode() == obot::VELOCITY && r.supervisor.error().all == 0);
        r.send(obot::OPEN);
        r.run(1, false);
        CHECK(r.mode() == obot::OPEN && !r.supervisor.error().sequence);
        r.supervisor.host_timeout = 0;
        r.send(obot::VELOCITY, 3);
        r.run(10, false);
        CHECK(r.mode() == obot::VELOCITY);
        // requests to the board are no modes of the motor, and a fault is one by request
        r.send(obot::DRIVER_ENABLE);
        r.run(dt, false);
        CHECK(r.mode() == obot::OPEN && !r.supervisor.error().fault);
        r.send(obot::FAULT);
        r.run(dt, false);
        CHECK(r.mode() == obot::OPEN && r.supervisor.error().host_fault && r.supervisor.error().fault);
    }
    std::printf("supervisor: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
