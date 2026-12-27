module;
#include <cstdint>
#include <limits>
#include "../motorlib/motor_messages/motor_messages.h"

export module control.motor_controller;
export import control.foc;
export import control.latest;

// The main loop's controllers, from motorlib/controller and the mode handling
// of motorlib/main_loop.h: a host command (obot::MotorCommand) selects the
// mode, the controller of that mode turns the measurements into a current,
// and the result is the fast loop's FOC command. An importer that names the
// obot message types includes motor_messages.h itself.
export {
struct MotorControllerParam {
    PIDParam position{};                        // rad -> A
    float position_velocity_limit = 0;          // rad/s on the desired position, 0: none
    float position_desired_filter_hz = 0;
    // s, position and impedance modes: between the host's commands the desired position
    // goes on at the desired velocity, for this long at most after a command. Without
    // (0) it stays, and a host that sends a trajectory slower than the main loop gets
    // a step in the position error at each command. A time of two or so of the host's
    // periods covers a late command. A command that is sent once with a velocity moves
    // its position by the velocity times this.
    float position_extrapolation_time = 0;
    PIDParam velocity{};                        // rad/s -> A
    NotchParam velocity_notch{};                // on the measured velocity
    float acceleration_limit = 0;               // rad/s^2 on the desired velocity, 0: none
    PIDParam torque{};                          // Nm -> A
    PIDParam impedance{};                       // rad -> Nm, kp and kd are the default stiffness and damping
    float rollover = 0;                         // rad: the motor position wraps at +-rollover, 0: it doesn't
};

template <MotorControllerParam param, float dt>
class PositionController {
 public:
    constexpr PositionController() = default;
    void init(float motor_position) {
        controller_.init(motor_position);
        desired_filter_.init(motor_position);
    }
    float step(const obot::MotorCommand& command, float motor_position) {
        const float position_desired = desired_filter_.update(command.position_desired);
        return controller_.step(position_desired, command.velocity_desired, motor_position, velocity_limit) + command.current_desired;
    }
    PIDController& pid() { return controller_; }    // for tuning
 private:
    static constexpr float velocity_limit = param.position_velocity_limit == 0 ? control_infinity : param.position_velocity_limit;
    PIDController controller_{dt, param.position};
    SecondOrderLowPassFilter desired_filter_{dt, param.position_desired_filter_hz};
};

template <MotorControllerParam param, float dt>
class VelocityController {
 public:
    constexpr VelocityController() = default;
    // The filters begin at the speed of now, and not at the one at which this controller was left
    void init(float motor_position, float motor_velocity = 0) {
        controller_.init(0);    // can only switch into this mode at zero velocity without glitch
        last_motor_position_ = motor_position;
        velocity_filter_.init(motor_velocity);
        notch_.init(motor_velocity);
    }
    float step(const obot::MotorCommand& command, float motor_position) {
        const float difference = param.rollover == 0 ? motor_position - last_motor_position_ : wrap1_diff(motor_position, last_motor_position_, param.rollover);
        last_motor_position_ = motor_position;
        const float velocity_measured = notch_.update(velocity_filter_.update(difference / dt));
        return controller_.step(command.velocity_desired, 0, velocity_measured, acceleration_limit) + command.current_desired;
    }
    // for tuning
    PIDController& pid() { return controller_; }
    void set_velocity_filter_frequency(float frequency_hz) { velocity_filter_.set_frequency(dt, frequency_hz); }
    float get_velocity_filter_frequency() const { return velocity_filter_.get_frequency(dt); }
    void set_notch(const NotchParam& notch) {
        notch_.set(dt, notch);
        notch_.init(velocity_filter_.get_value());
    }
    const NotchParam& get_notch() const { return notch_.param(); }

 private:
    static constexpr float acceleration_limit = param.acceleration_limit == 0 ? control_infinity : param.acceleration_limit;
    float last_motor_position_ = 0;
    PIDController controller_{dt, param.velocity};
    FirstOrderLowPassFilter velocity_filter_{dt, param.velocity.velocity_filter_frequency_hz};
    NotchFilter notch_{dt, param.velocity_notch};
};

template <MotorControllerParam param, float dt>
class TorqueController {
 public:
    constexpr TorqueController() = default;
    void init(float torque) { controller_.init(torque); }
    float step(const obot::MotorCommand& command, float torque) {
        return controller_.step(command.torque_desired, 0, torque) + command.current_desired;
    }
    float step(float torque_desired, float torque_dot_desired, float torque) {
        return controller_.step(torque_desired, torque_dot_desired, torque);
    }

 private:
    PIDController controller_{dt, param.torque};
};

// Stiffness and damping around a position give a torque, which the torque
// controller turns into a current
template <MotorControllerParam param, float dt>
class ImpedanceController {
 public:
    constexpr ImpedanceController() = default;
    void init(float motor_position, float torque) {
        impedance_controller_.init(motor_position);
        torque_controller_.init(torque);
        last_torque_desired_ = 0;
    }
    float step(const obot::MotorCommand& command_raw, float motor_position, float torque) {
        const obot::ImpedanceCommand& command = command_raw.impedance;
        impedance_controller_.kp_ = command.stiffness == 0 ? param.impedance.kp : command.stiffness;
        impedance_controller_.kd_ = command.damping == 0 ? param.impedance.kd : command.damping;
        const float torque_desired = impedance_controller_.step(command.position_desired, command.velocity_desired, motor_position) +
                                     command.torque_desired;
        const float torque_dot_desired = (torque_desired - last_torque_desired_) / dt + command.torque_dot_desired;
        last_torque_desired_ = torque_desired;
        return torque_controller_.step(torque_desired, torque_dot_desired, torque) + command.current_desired;
    }

 private:
    PIDController impedance_controller_{dt, param.impedance};
    TorqueController<param, dt> torque_controller_{};
    float last_torque_desired_ = 0;
};

// The floats a mode uses must be numbers for a command to be taken, and of a size that
// a command can have. One of 1e30 is finite too, but the controllers' arithmetic is
// not after it: a gain times it is infinite, two of those cancel to no number at all,
// and that stays in a controller's sums until its mode is left. So less than 1e9 in
// rad, rad/s, A, V, Nm and the gains, which is beyond any motor and far from the end
// of a float.
inline constexpr float command_magnitude_max = 1e9f;
constexpr bool command_number(float f) { return f > -command_magnitude_max && f < command_magnitude_max; }
static_assert(command_number(0) && command_number(-1e8f) && !command_number(1e9f) && !command_number(-3e38f) && !command_number(control_infinity) &&
              !command_number(-control_infinity) && !command_number(std::numeric_limits<float>::quiet_NaN()));
constexpr bool motor_command_valid(const obot::MotorCommand& command) {
    switch (command.mode_desired) {
        case obot::CURRENT:
        case obot::PHASE_LOCK:
            return command_number(command.current_desired);
        case obot::POSITION:
            return command_number(command.position_desired) && command_number(command.velocity_desired) && command_number(command.current_desired);
        case obot::VELOCITY:
            return command_number(command.velocity_desired) && command_number(command.current_desired);
        case obot::TORQUE:
            return command_number(command.torque_desired) && command_number(command.current_desired);
        case obot::IMPEDANCE:
            return command_number(command.impedance.position_desired) && command_number(command.impedance.velocity_desired) &&
                   command_number(command.impedance.torque_desired) && command_number(command.impedance.current_desired) &&
                   command_number(command.impedance.torque_dot_desired) && command_number(command.impedance.stiffness) &&
                   command_number(command.impedance.damping);
        case obot::VOLTAGE:
            return command_number(command.voltage.voltage_desired);
        default:
            return true;
    }
}

// The main loop's controller policy. HostCommand::read(uint32_t& count) is the newest
// obot::MotorCommand from the host, and count a number that is another one for
// every command that has come in (Latest::read does that). The status needs
//   fast_loop.measured: timestamp, motor_position, motor_velocity, motor_encoder
//   fast_loop.controller: a FOCStatus
//   sensors: output_position, torque
// Modes: open, damped, current, position, velocity, torque, impedance,
// voltage and phase lock. Any other mode is open. An invalid command is
// dropped and the previous one stays.
template <MotorControllerParam param, float dt, typename HostCommand>
struct MotorControllerPolicy {
    template <typename Status>
    typename Status::ExpectedCommand update(const Status& s) {
        uint32_t count;
        const obot::MotorCommand host_command = HostCommand::read(count);
        if (motor_command_valid(host_command)) {
            if (count != command_count) command_age = 0;
            command = host_command;
        } else {
            invalid_command_count = invalid_command_count + 1;
        }
        command_count = count;
        // how far the desired position of this command has gone on since it came
        const float age = command_age * dt;
        const float extrapolation_time = age < position_extrapolation_time ? age : position_extrapolation_time;
        if (command_age < 0x7fffffff) command_age = command_age + 1;

        const float motor_position = s.fast_loop.measured.motor_position;
        const float torque = s.sensors.torque;
        if (command.mode_desired != mode) {
            switch (command.mode_desired) {
                case obot::POSITION: position_controller.init(motor_position); break;
                case obot::VELOCITY: velocity_controller.init(motor_position, s.fast_loop.measured.motor_velocity); break;
                case obot::TORQUE: torque_controller.init(torque); break;
                case obot::IMPEDANCE: impedance_controller.init(motor_position, torque); break;
            }
            mode = command.mode_desired;
        }

        FOCCommand foc{};
        switch (mode) {
            case obot::DAMPED:
                foc.mode = FOCMode::BRAKE;
                break;
            case obot::CURRENT:
                foc.mode = FOCMode::CURRENT;
                foc.i_q = command.current_desired;
                break;
            case obot::POSITION: {
                obot::MotorCommand extrapolated = command;
                extrapolated.position_desired += command.velocity_desired * extrapolation_time;
                foc.mode = FOCMode::CURRENT;
                foc.i_q = position_controller.step(extrapolated, motor_position);
                break;
            }
            case obot::VELOCITY:
                foc.mode = FOCMode::CURRENT;
                foc.i_q = velocity_controller.step(command, motor_position);
                break;
            case obot::TORQUE:
                foc.mode = FOCMode::CURRENT;
                foc.i_q = torque_controller.step(command, torque);
                break;
            case obot::IMPEDANCE: {
                obot::MotorCommand extrapolated = command;
                extrapolated.impedance.position_desired += command.impedance.velocity_desired * extrapolation_time;
                foc.mode = FOCMode::CURRENT;
                foc.i_q = impedance_controller.step(extrapolated, motor_position, torque);
                break;
            }
            case obot::VOLTAGE:
                foc.mode = FOCMode::VOLTAGE;
                foc.v_q = command.voltage.voltage_desired;
                break;
            case obot::PHASE_LOCK:
                foc.mode = FOCMode::PHASE_LOCK;
                foc.i_d = command.current_desired;
                break;
            default:    // open, and the modes that aren't here
                foc.mode = FOCMode::OPEN;
                break;
        }

        // for the host, in the obot status layout
        obot::MotorStatusRegular host_status{};
        host_status.mcu_timestamp = s.fast_loop.measured.timestamp;
        host_status.host_timestamp_received = command.host_timestamp;
        host_status.motor_position = motor_position;
        host_status.joint_position = s.sensors.output_position;
        host_status.iq = s.fast_loop.controller.i_q;
        host_status.torque = torque;
        host_status.flags.mode = foc.mode == FOCMode::OPEN ? static_cast<uint8_t>(obot::OPEN) : mode;
        host_status.iq_desired = foc.i_q;
        host_status.motor_velocity = s.fast_loop.measured.motor_velocity;
        host_status.motor_encoder = s.fast_loop.measured.motor_encoder;
        status.write(host_status);

        return {foc};
    }

    obot::MotorCommand command{};
    uint32_t command_count = 0;     // HostCommand's count of the command in use
    uint32_t command_age = 0;       // main loop passes since it came
    float position_extrapolation_time = param.position_extrapolation_time;  // in use: can be tuned while it runs
    uint8_t mode = obot::OPEN;
    volatile uint32_t invalid_command_count = 0;
    PositionController<param, dt> position_controller{};
    VelocityController<param, dt> velocity_controller{};
    TorqueController<param, dt> torque_controller{};
    ImpedanceController<param, dt> impedance_controller{};
    Latest<obot::MotorStatusRegular> status{};
};
}
