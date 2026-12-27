module;
#include <cmath>
#include <cstdint>
export module control.winding;
import control.sincos;

// The temperature of a motor's winding, from its resistance and from the heat
// that the current makes in it.
//
// The resistance comes from a probe: a d current, which makes next to no
// torque, at two levels one after the other. The difference of the two
// voltages over that of the currents is the resistance. What is the same at
// both levels falls out of it: an offset, the back emf that an electrical zero
// a few degrees off leaves on the d axis, and most of the deadband's error,
// whose rest is taken from a table. Between the probes a thermal model goes on
// with the temperature: the copper's heat into one heat capacity, and from
// there to the surroundings. A probe corrects it as a Kalman filter does.
//
// Units: peak A and peak V of a phase, as in foc.cppm.

export {
// What the voltage of a phase falls short of the commanded one, in the
// direction of its current: as a part of the bus voltage at some currents,
// with 0 at 0 A, straight lines between them and constant beyond the last
struct DeadbandParam {
    static constexpr int points = 6;
    float current[points] = {};             // A, rising
    float loss[points] = {};                // of the bus voltage
};
constexpr float deadband_loss(const DeadbandParam& param, float current) {
    const float magnitude = current < 0 ? -current : current;
    float last_current = 0, last_loss = 0;
    for (int i = 0; i < DeadbandParam::points; i++) {
        if (magnitude < param.current[i]) {
            last_loss += (param.loss[i] - last_loss) * (magnitude - last_current) / (param.current[i] - last_current);
            break;
        }
        last_current = param.current[i];
        last_loss = param.loss[i];
    }
    return current < 0 ? -last_loss : last_loss;
}

// The same for currents in the d, q frame at an electrical angle, with the transforms of foc.cppm
struct DQ {
    float d, q;
};
inline DQ deadband_dq(const DeadbandParam& param, float angle, float i_d, float i_q) {
    const Sincos sc = sincos1(angle);
    constexpr float half_sqrt3 = .8660254f;
    const float alpha = sc.cos * i_d + sc.sin * i_q, beta = -sc.sin * i_d + sc.cos * i_q;
    const float a = deadband_loss(param, alpha), b = deadband_loss(param, -.5f * alpha + half_sqrt3 * beta), c = deadband_loss(param, -.5f * alpha - half_sqrt3 * beta);
    const float error_alpha = (2 * a - b - c) / 3, error_beta = (b - c) / (2 * half_sqrt3);
    return {sc.cos * error_alpha - sc.sin * error_beta, sc.sin * error_alpha + sc.cos * error_beta};
}

struct WindingParam {
    float resistance_25 = 0;                // ohm of a phase at 25 deg C. 0: there is no estimate
    float num_poles = 1;                    // electrical revolutions per one of the shaft
    DeadbandParam deadband{};
    float heat_capacity = 150;              // J/K
    float thermal_resistance = 3;           // K/W to the surroundings
    float ambient = 25;                     // deg C
    float probe_low = 3, probe_high = 5;    // A
    float probe_period = 60;                // s from one to the next while the motor is controlled, 0: on request only
    float velocity_max = 3;                 // rad/s: no probe above it
    float current_max = 2;                  // A of i_q: the same
    float velocity_error_max = .7f;         // rad/s from the desired velocity: a probe ends at once
    float temperature_coefficient = .00393f;    // 1/K at 25 deg C, copper
    float probe_error = 3;                  // deg C, of one probe
    float current_limit = 0;                // A, peak of a phase, as long as nothing is warm. 0: none
    float temperature_warm = 70, temperature_hot = 90;      // deg C of the winding: the limit goes down from the one to the other
    float board_warm = 85, board_hot = 105;                 // and the same for the board
    // A that are always left. A motor that holds something has to go on with it: with a limit
    // of 0 a wheel began to turn under a velocity controller that should have held it
    float current_hold = 3;
    float model_error = .15f;               // of the heat that the model has wrong
};

struct WindingInput {
    float i_d = 0, i_q = 0, v_d = 0;        // measured currents, commanded voltage
    float electrical_position = 0;          // rad at the shaft
    float velocity = 0;                     // rad/s, may be noisy
    float velocity_desired = 0;
    float bus_voltage = 0;
    // A position or velocity controller holds the motor. With an electrical zero
    // that is a few degrees off, a d current makes some torque, which a motor
    // under current control alone would follow
    bool controlled = false;
    bool automatic = true;                  // false: only a probe that is asked for, and one of its own ends
};

template <WindingParam param, float dt>
class WindingTemperature {
 public:
    enum Result : int {
        NONE        = 0,
        OK          = 1,
        MOVED       = 2,          // too fast, or too much current
        IMPLAUSIBLE = 3,    // not a resistance of this motor
        STOPPED     = 4,        // the motor was switched off
    };

    // In every pass of the main loop. The result is the d current that goes on top of the command
    float update(const WindingInput& in) {
        if constexpr (param.resistance_25 == 0) return 0;
        // the slow part every tenth time: the main loop has no cycles to give away
        if (++tick_ >= divider) {
            tick_ = 0;
            velocity_ += velocity_alpha * (in.velocity - velocity_);
            velocity_desired_ += velocity_alpha * (in.velocity_desired - velocity_desired_);    // as late as the measured one
            model(in.i_d * in.i_d + in.i_q * in.i_q);
        } else if (step_ == 0) {
            return 0;
        }
        const float passed = step_ == 0 ? divider * dt : dt;
        if (!in.controlled) {
            // a request is not kept for a time when nobody thinks of it any more
            if (step_ != 0 || probe_request) finish(STOPPED);
            probe_request = false;
            since_ = since_ < 1e6f ? since_ + passed : since_;
            return 0;
        }
        since_ += passed;
        if (step_ != 0 && !requested_ && !in.automatic) {
            finish(STOPPED);
            return 0;
        }
        const bool quiet = std::fabs(velocity_) < param.velocity_max && std::fabs(in.i_q) < param.current_max;
        if (step_ == 0) {
            const bool due = probe_request || (in.automatic && probe_period > 0 && since_ > (probes == 0 ? first_probe : probe_period));
            if (!due || !quiet) return 0;
            requested_ = probe_request;
            probe_request = false;
            sum_[0] = sum_[1] = {};
        }
        step_ = step_ + 1;
        // up, level, up, level, down
        const float t = step_ * dt;
        // the d current goes off at once
        if (std::fabs(velocity_ - velocity_desired_) > param.velocity_error_max || std::fabs(velocity_) > 1.5f * param.velocity_max ||
            std::fabs(in.i_q) > 1.5f * param.current_max) {
            finish(MOVED);
            return 0;
        }
        if (t < ramp) return param.probe_low * t / ramp;
        if (t < ramp + settle + average) {
            if (t > ramp + settle) sum(sum_[0], in);
            return param.probe_low;
        }
        const float t1 = t - (ramp + settle + average);
        if (t1 < ramp) return param.probe_low + (param.probe_high - param.probe_low) * t1 / ramp;
        if (t1 < ramp + settle + average) {
            if (t1 > ramp + settle) sum(sum_[1], in);
            return param.probe_high;
        }
        const float t2 = t1 - (ramp + settle + average);
        if (t2 < ramp) return param.probe_high * (1 - t2 / ramp);
        evaluate();
        return 0;
    }

    float resistance_at(float temperature) const { return resistance_25 * (1 + param.temperature_coefficient * (temperature - 25)); }
    float temperature_of(float resistance) const { return 25 + (resistance / resistance_25 - 1) / param.temperature_coefficient; }
    // The last probe was at this temperature: the resistance at 25 deg C from it. False: there is none.
    // Not while update() may come in between
    bool calibrate(float temperature_now) {
        if (probes == 0) return false;
        const float at_25 = resistance / (1 + param.temperature_coefficient * (temperature_now - 25));
        if (!(at_25 > .5f * param.resistance_25 && at_25 < 2 * param.resistance_25)) return false;
        resistance_25 = at_25;
        temperature = temperature_now;
        variance_ = param.probe_error * param.probe_error;
        deviation_ = param.probe_error;
        pending_ = pending_deviation_ = 0;
        steps_ = 0;
        return true;
    }

    float resistance_25 = param.resistance_25;          // in use: from the board's calibration if it has one
    float probe_period = param.probe_period;
    volatile bool probe_request = false;
    volatile float temperature = param.ambient;         // deg C, the estimate
    volatile float resistance = 0;                      // ohm, from the last probe
    volatile uint32_t probes = 0;                       // good ones
    volatile int result = NONE;                         // of the last one
    // A. With the winding as warm as it may well be: the estimate and its deviation
    float current_limit(float board_temperature = 0) const {
        if constexpr (param.resistance_25 == 0) return param.current_limit;
        // 1 while it is not warm, 0 from hot on, and for a temperature that is none
        constexpr auto left = [](float temperature, float warm, float hot) {
            const float x = (hot - temperature) / (hot - warm);
            return x >= 1 ? 1.f : x > 0 ? x
                                        : 0.f;
        };
        const float winding = left(temperature + deviation_, param.temperature_warm, param.temperature_hot);
        const float board = left(board_temperature, param.board_warm, param.board_hot);
        return param.current_hold + (param.current_limit - param.current_hold) * (winding < board ? winding : board);
    }
    float deviation() const { return std::sqrt(variance_); }    // deg C, how far off the estimate may be

 private:
    static constexpr float ramp = .05f, settle = .05f, average = .1f;       // s
    static constexpr float first_probe = 1;
    static constexpr uint32_t divider = 10;
    static constexpr float velocity_alpha = 2 * 3.14159f * 20 * dt * divider;
    struct Sum {
        float voltage = 0, current = 0;
        uint32_t n = 0;
    };

    void sum(Sum& s, const WindingInput& in) {
        s.voltage += in.v_d - deadband_d(in);
        s.current += in.i_d;
        s.n++;
    }
    static float deadband_d(const WindingInput& in) { return in.bus_voltage * deadband_dq(param.deadband, in.electrical_position * param.num_poles, in.i_d, in.i_q).d; }
    void model(float current_squared) {
        const float r = resistance_at(temperature);
        const float heat = 1.5f * r * current_squared;
        const float rise = divider * dt / param.heat_capacity;
        // a float's last digit is more than what one step adds
        pending_ += rise * (heat - (temperature - param.ambient) / param.thermal_resistance);
        const float wrong = param.model_error * rise * heat;
        pending_deviation_ += wrong;
        if (++steps_ < 100) return;
        steps_ = 0;
        temperature = temperature + pending_;
        pending_ = 0;
        const float deviation = std::sqrt(variance_) + pending_deviation_;
        pending_deviation_ = 0;
        variance_ = deviation * deviation;
        deviation_ = deviation;
    }
    void evaluate() {
        const float current = sum_[1].current / sum_[1].n - sum_[0].current / sum_[0].n;
        const float voltage = sum_[1].voltage / sum_[1].n - sum_[0].voltage / sum_[0].n;
        const float r = voltage / current;
        if (!(current > .5f * (param.probe_high - param.probe_low) && r > .6f * resistance_25 && r < 2 * resistance_25)) return finish(IMPLAUSIBLE);
        resistance = r;
        const float gain = variance_ / (variance_ + param.probe_error * param.probe_error);
        temperature = temperature + gain * (temperature_of(r) - temperature);
        variance_ = variance_ * (1 - gain);
        deviation_ = std::sqrt(variance_);
        probes = probes + 1;
        finish(OK);
    }
    void finish(Result r) {
        result = r;
        step_ = 0;
        since_ = 0;
    }

    uint32_t step_ = 0, steps_ = 0, tick_ = 0;
    bool requested_ = false;                // the probe that runs
    float since_ = 0, velocity_ = 0, velocity_desired_ = 0;
    Sum sum_[2];
    float deviation_ = 20;                  // the root of that, for every pass of the main loop
    float variance_ = 400;                  // (20 deg C)^2: at the start the motor may be hot
    float pending_ = 0, pending_deviation_ = 0;
};
}
