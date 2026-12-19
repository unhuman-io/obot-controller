module;
#include <cstdint>
#include <limits>
#include <numbers>

export module control.control_fun;

// The control building blocks of motorlib/control_fun.h, with their
// parameters fixed at construction: an object built from a constexpr
// parameter struct is constant initialized, so it can be a member of the
// constinit loops.
export {
inline constexpr float control_infinity = std::numeric_limits<float>::infinity();

constexpr float fsat(float a, float sat) {
    float b = a > sat ? sat : a;
    b = b < -sat ? -sat : b;
    return b;
}

constexpr float fsat2(float a, float min, float max) {
    float b = a > max ? max : a;
    b = b < min ? min : b;
    return b;
}

constexpr float fabsf2(float f) { return f >= 0 ? f : -f; }

constexpr bool is_finite(float f) { return f - f == 0; }

// value in -rollover..rollover
template <class T>
constexpr T wrap1(T value, T rollover) {
    T diff = 2 * rollover;
    if (value > rollover) value -= diff;
    if (value < -rollover) value += diff;
    return value;
}

// An angle of the motor's shaft in turns as an unsigned 0.32 fixed point
// number (UQ0.32: 2^32 is one turn) from an encoder's counts and back. Whole
// turns drop out.
constexpr uint32_t turn_from_counts(int32_t counts, int32_t cpr) {
    const int64_t in_turn = (static_cast<int64_t>(counts) % cpr + cpr) % cpr;
    return static_cast<uint32_t>(((static_cast<uint64_t>(in_turn) << 32) + cpr / 2) / cpr);
}
constexpr int32_t counts_from_turn(uint32_t turn, int32_t cpr) {
    return static_cast<int32_t>((static_cast<uint64_t>(turn) * cpr + 0x80000000u) >> 32) % cpr;
}
static_assert(turn_from_counts(-1, 1 << 24) == 0xFFFFFF00 && turn_from_counts((1 << 24) + 1, 1 << 24) == 0x100 &&
              turn_from_counts(512, 2048) == 0x40000000 && turn_from_counts(1, 3) == 0x55555555);
static_assert(counts_from_turn(0xFFFFFF00, 1 << 24) == (1 << 24) - 1 && counts_from_turn(0xFFFFFFFF, 1 << 24) == 0 &&
              counts_from_turn(0x40000000, 2048) == 512 && counts_from_turn(0x55555555, 3) == 1);

// value - value2 across the rollover
template <class T>
constexpr T wrap1_diff(T value, T value2, T rollover) {
    T diff = value - value2;
    T diff2 = 2 * rollover;
    if (diff > rollover) diff = diff - diff2;
    if (diff < -rollover) diff = diff + diff2;
    return diff;
}

// frequency_hz 0: no filtering
class FirstOrderLowPassFilter {
 public:
    constexpr FirstOrderLowPassFilter(float dt, float frequency_hz = 0) :
        alpha_(frequency_hz == 0 ? 1 : 2 * std::numbers::pi_v<float> * dt * frequency_hz / (2 * std::numbers::pi_v<float> * dt * frequency_hz + 1)) {}
    constexpr void init(float value) { value_ = value; }
    constexpr float update(float value) {
        value_ = alpha_ * value + (1 - alpha_) * value_;
        return value_;
    }
    constexpr float get_value() const { return value_; }
    // for tuning: a new corner frequency, and the one in use (0: no filtering)
    constexpr void set_frequency(float dt, float frequency_hz) { *this = FirstOrderLowPassFilter(dt, frequency_hz).with_value(value_); }
    constexpr float get_frequency(float dt) const { return alpha_ == 1 ? 0 : alpha_ / (1 - alpha_) / (2 * std::numbers::pi_v<float> * dt); }

 private:
    constexpr FirstOrderLowPassFilter with_value(float value) const {
        FirstOrderLowPassFilter filter = *this;
        filter.value_ = value;
        return filter;
    }
    float value_ = 0;
    float alpha_;
};

class SecondOrderLowPassFilter {
 public:
    constexpr SecondOrderLowPassFilter(float dt, float frequency_hz = 0) :
        low_pass_1_(dt, frequency_hz),
        low_pass_2_(dt, frequency_hz) {}
    constexpr void init(float value) {
        low_pass_1_.init(value);
        low_pass_2_.init(value);
    }
    constexpr float update(float value) { return low_pass_2_.update(low_pass_1_.update(value)); }
    constexpr float get_value() const { return low_pass_2_.get_value(); }
    constexpr void set_frequency(float dt, float frequency_hz) {
        low_pass_1_.set_frequency(dt, frequency_hz);
        low_pass_2_.set_frequency(dt, frequency_hz);
    }
    constexpr float get_frequency(float dt) const { return low_pass_1_.get_frequency(dt); }

 private:
    FirstOrderLowPassFilter low_pass_1_, low_pass_2_;
};

// Takes a resonance out of a loop: the gain is zero_damping / damping at the
// frequency and 1 far from it. damping is the width, and what it costs in
// phase below. frequency_hz 0: no filter.
struct NotchParam {
    float frequency_hz = 0, zero_damping = 0, damping = 0;
};
class NotchFilter {
 public:
    constexpr NotchFilter(float dt, const NotchParam& param = {}) { set(dt, param); }
    constexpr void set(float dt, const NotchParam& param) {
        param_ = param;
        // tan of half the angle per step, by its series: 1e-5 off at a tenth of the rate
        const float x = std::numbers::pi_v<float> * param.frequency_hz * dt, x2 = x * x;
        on_ = x > 0 && x < .5f && param.damping > 0 && param.zero_damping >= 0;
        if (!on_) return;
        const float k = x * (1 + x2 * (1.f / 3 + x2 * (2.f / 15 + x2 * (17.f / 315)))), k2 = k * k;
        const float scale = 1 / (1 + 2 * param.damping * k + k2);
        b0_ = (1 + 2 * param.zero_damping * k + k2) * scale;
        b2_ = (1 - 2 * param.zero_damping * k + k2) * scale;
        a1_ = 2 * (k2 - 1) * scale;     // b1 too
        a2_ = (1 - 2 * param.damping * k + k2) * scale;
    }
    constexpr void init(float value) {
        s1_ = value * (1 - b0_);
        s2_ = value * (b2_ - a2_);
    }
    constexpr float update(float value) {
        if (!on_) return value;
        const float out = b0_ * value + s1_;
        s1_ = a1_ * (value - out) + s2_;
        s2_ = b2_ * value - a2_ * out;
        return out;
    }
    constexpr const NotchParam& param() const { return param_; }

 private:
    NotchParam param_{};
    bool on_ = false;
    float b0_ = 1, b2_ = 0, a1_ = 0, a2_ = 0, s1_ = 0, s2_ = 0;
};

// limit per step, 0: no limit
class RateLimiter {
 public:
    constexpr RateLimiter(float limit = 0) :
        limit_(limit == 0 ? control_infinity : limit) {}
    constexpr void set_limit(float limit) { limit_ = limit == 0 ? control_infinity : limit; }
    constexpr void init(float value) { last_value_ = value; }
    constexpr float step(float value) {
        float out_value = value;
        if (value > last_value_ + limit_) {
            out_value = last_value_ + limit_;
        } else if (value < last_value_ - limit_) {
            out_value = last_value_ - limit_;
        }
        last_value_ = out_value;
        return out_value;
    }

 private:
    float limit_;
    float last_value_ = 0;
};

// ki is per step, as in motorlib
struct PIParam {
    float kp = 0, ki = 0, ki_limit = 0, command_max = 0;
};

class PIController {
 public:
    constexpr PIController(const PIParam& param) :
        param_(param) {}
    constexpr void init() { ki_sum_ = 0; }
    constexpr float step(float desired, float measured) {
        float error = desired - measured;
        ki_sum_ = fsat(ki_sum_ + param_.ki * error, param_.ki_limit);
        return fsat(param_.kp * error + ki_sum_, param_.command_max);
    }
    PIParam param_;         // in use: can be tuned while it runs
 private:
    float ki_sum_ = 0;
};

struct PIDParam {
    float kp = 0, ki = 0, ki_limit = 0, kd = 0, command_max = 0;
    float velocity_filter_frequency_hz = 0, output_filter_frequency_hz = 0;
};

// out = (ki/s + kp + kd*s) * error
// with s*error from velocity_desired and the velocity of measured through a
// second order filter, ki/s * error saturated at ki_limit, out through a
// first order filter (for a lead controller) and saturated at command_max.
// velocity_limit limits the rate of the desired value.
class PIDController {
 public:
    constexpr PIDController(float dt, const PIDParam& param) :
        kp_(param.kp),
        kd_(param.kd),
        ki_(param.ki),
        ki_limit_(param.ki_limit),
        command_max_(param.command_max),
        velocity_filter_(dt, param.velocity_filter_frequency_hz),
        output_filter_(dt, param.output_filter_frequency_hz),
        dt_(dt) {}
    constexpr void init(float measured) {
        rate_limit_.init(measured);
        ki_sum_ = 0;
        measured_last_ = measured;
        velocity_filter_.init(0);
        output_filter_.init(0);
    }
    constexpr float step(float desired, float velocity_desired, float measured, float velocity_limit = control_infinity) {
        rate_limit_.set_limit(fabsf2(velocity_limit * dt_));
        float proxy_desired = rate_limit_.step(desired);
        float proxy_velocity_desired = fsat(velocity_desired, velocity_limit);
        float error = proxy_desired - measured;
        float velocity_measured = velocity_filter_.update((measured - measured_last_) / dt_);
        float error_dot = proxy_velocity_desired - velocity_measured;
        measured_last_ = measured;
        ki_sum_ = fsat(ki_sum_ + ki_ * dt_ * error, ki_limit_ < output_limit_ ? ki_limit_ : output_limit_);
        float filtered_out = output_filter_.update(kp_ * error + ki_sum_ + kd_ * error_dot);
        return fsat(filtered_out, command_max_ < output_limit_ ? command_max_ : output_limit_);
    }

    constexpr void set_velocity_filter_frequency(float frequency_hz) { velocity_filter_.set_frequency(dt_, frequency_hz); }
    constexpr float get_velocity_filter_frequency() const { return velocity_filter_.get_frequency(dt_); }
    constexpr void set_output_filter_frequency(float frequency_hz) { output_filter_.set_frequency(dt_, frequency_hz); }
    constexpr float get_output_filter_frequency() const { return output_filter_.get_frequency(dt_); }

    float kp_, kd_, ki_, ki_limit_, command_max_;   // in use: can be tuned while it runs
    float output_limit_ = control_infinity;         // what may be had of it at the moment, for the integral too
 private:
    float ki_sum_ = 0;
    SecondOrderLowPassFilter velocity_filter_;
    FirstOrderLowPassFilter output_filter_;
    float measured_last_ = 0;
    float dt_;
    RateLimiter rate_limit_;
};
}
