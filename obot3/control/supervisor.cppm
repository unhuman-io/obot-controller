module;
#include <cstdint>
#include "../motorlib/motor_messages/motor_messages.h"

export module control.supervisor;

export {
// What stands between the host's commands and the motor: the start of the
// motor, the faults and the host's silence. It is asked once per main loop
// for the command that the controllers get (control/motor_controller.cppm).
//
//   WAIT     the motor is off until its supply, gate driver and encoder are there
//   ZERO     0 V on the motor, for the current sensors to find their zero
//   ALIGN    the rotor is pulled to a known electrical angle, if that of the
//            encoder is not known already
//   RUN      the host's commands
//
// A fault switches the motor off and stays until the host clears it
// (CLEAR_FAULTS), which starts again at WAIT. What is known by then, the
// zeros, is not measured again.

struct SupervisorParam {
    float bus_voltage_min = 8, bus_voltage_max = 58;    // V
    float zero_time = .5f;                              // s
    float align_current = 0, align_time = 2;            // A, s
    // s without a command until the motor is braked (its windings shorted),
    // 0: never. No fault: the next command is followed.
    float host_timeout = 0;
};

struct SupervisorInput {
    bool driver_ready = false;      // the gate driver is enabled and has its settings
    bool driver_fault = false;
    bool encoder_fault = false;
    bool overcurrent = false;
    bool init_failure = false;      // something that the board needs did not start
    bool zero_known = false;        // the encoder's electrical zero
    float bus_voltage = 0;
};

enum class SupervisorPhase : uint8_t { WAIT,
                                       ZERO,
                                       ALIGN,
                                       RUN };

template <SupervisorParam param, float dt>
class Supervisor {
 public:
    // count is another number for every command that has come in
    obot::MotorCommand update(const obot::MotorCommand& host, uint32_t count, const SupervisorInput& in) {
        const bool is_new = count != last_count_;
        last_count_ = count;
        if (is_new) silence_ = 0;
        else if (silence_ < 0x7fffffff) silence_++;

        if (is_new && host.mode_desired == obot::CLEAR_FAULTS) {
            error_ = {};
            phase = SupervisorPhase::WAIT;
            driver_clear_request = true;
        }
        const bool voltage_low = in.bus_voltage<param.bus_voltage_min, voltage_high = in.bus_voltage> param.bus_voltage_max;
        if (phase != SupervisorPhase::WAIT) {
            if (voltage_low) error_.bus_voltage_low = 1;
            if (in.driver_fault) error_.driver_fault = 1;
            if (!in.driver_ready) error_.driver_not_enabled = 1;
            if (in.encoder_fault) error_.motor_encoder = 1;
            if (in.overcurrent) error_.motor_overcurrent = 1;
        }
        if (voltage_high) error_.bus_voltage_high = 1;
        if (in.init_failure) error_.init_failure = 1;
        if (is_new && host.mode_desired == obot::FAULT) error_.host_fault = 1;
        if (!fault && error_.all != 0) {
            fault_phase = phase;
            fault_ticks = ticks_;
        }
        fault = error_.all != 0;

        obot::MotorCommand command{};
        command.host_timestamp = host.host_timestamp;
        command.mode_desired = obot::OPEN;
        timed_out = false;
        if (fault) return command;
        ticks_++;
        switch (phase) {
            case SupervisorPhase::WAIT:
                if (voltage_low || !in.driver_ready || in.driver_fault || in.encoder_fault) break;
                enter(!current_zero_known ? SupervisorPhase::ZERO : !in.zero_known ? SupervisorPhase::ALIGN
                                                                                   : SupervisorPhase::RUN);
                break;
            case SupervisorPhase::ZERO:
                command.mode_desired = obot::VOLTAGE;
                if (ticks_ * dt < param.zero_time) break;
                current_zero_known = true;
                enter(in.zero_known ? SupervisorPhase::RUN : SupervisorPhase::ALIGN);
                break;
            case SupervisorPhase::ALIGN:
                command.mode_desired = obot::PHASE_LOCK;
                // up over the first quarter: a step would put all the voltage there is on the motor
                command.current_desired = align_current * (ticks_ * dt < param.align_time / 4 ? ticks_ * dt / (param.align_time / 4) : 1);
                if (ticks_ * dt < param.align_time) break;
                aligned = true;
                enter(SupervisorPhase::RUN);
                break;
            case SupervisorPhase::RUN:
                if (align_request && host.mode_desired == obot::OPEN) {
                    align_request = false;
                    enter(SupervisorPhase::ALIGN);
                    break;
                }
                timed_out = host_timeout > 0 && host.mode_desired != obot::OPEN && silence_ * dt > host_timeout;
                if (timed_out) {
                    command.mode_desired = obot::DAMPED;
                } else if (host.mode_desired < obot::DRIVER_ENABLE) {       // a mode of the motor, not a request to the board
                    command = host;
                }
                break;
        }
        return command;
    }

    // For the status: the fault bit with what caused it, and without a fault what keeps the motor from running
    obot::MotorError error() const {
        obot::MotorError e = error_;
        if (phase == SupervisorPhase::WAIT) e.driver_not_enabled = 1;
        if (timed_out) e.sequence = 1;
        e.fault = fault || phase == SupervisorPhase::WAIT;
        return e;
    }

    SupervisorPhase phase = SupervisorPhase::WAIT;
    bool fault = false, timed_out = false;
    bool current_zero_known = false;
    // of the last fault: the phase that it came in, and the main loops since that began
    SupervisorPhase fault_phase = SupervisorPhase::WAIT;
    uint32_t fault_ticks = 0;
    float host_timeout = param.host_timeout;            // in use: can be changed while it runs
    float align_current = param.align_current;          // A, the same
    volatile bool align_request = false;                // an alignment now, when the host has the motor open
    volatile bool aligned = false;                      // one has ended: taken back by who uses it
    volatile bool driver_clear_request = false;         // the gate driver's own latched faults are to be cleared

 private:
    void enter(SupervisorPhase next) {
        phase = next;
        ticks_ = 0;
    }
    obot::MotorError error_{};
    uint32_t last_count_ = 0, silence_ = 0, ticks_ = 0;
};
}
