module;
#include <cmath>
#include <cstdint>
export module control.zero_check;
export import control.winding;
import control.sincos;

// How far the electrical zero is off, from the back emf while the motor turns.
//
// With the right zero the magnets' voltage is on the q axis alone. What the
// current controller commands is that voltage and what the resistance, the
// inductance and the deadband take, which is known. Products with the speed are
// summed up, so that an offset of the voltage goes out with the next turn the
// other way, and a faster turn counts for more.
//
// Units: peak A and peak V of a phase, as in foc.cppm, whose transforms make of a
// voltage in the d, q frame: v_d = R i_d + w L i_q + e_d, v_q = R i_q - w L i_d + e_q,
// with w the speed of the electrical angle, and e_q = w * flux if the zero is right.

export {
struct ZeroCheckParam {
    float inductance = 0;                   // H of a phase
    float num_poles = 1;                    // electrical revolutions per one of the shaft
    DeadbandParam deadband{};
    float velocity_min = .5f;               // rad/s of the shaft: nothing is learned below it
    float amount = 12;                      // rad^2/s of speed squared times time for a result: 3 s at 2 rad/s
    float time = 3;                         // s at the least, for the noise
};

struct ZeroCheckInput {
    float i_d = 0, i_q = 0, v_d = 0, v_q = 0;       // measured currents, commanded voltages
    float electrical_position = 0;          // rad at the shaft, in the electrical angle's direction
    float velocity = 0;                     // rad/s of it, may be noisy
    float bus_voltage = 0;
    float resistance = 0;                   // ohm of a phase
    bool running = false;                   // the current controller is on
};

template <ZeroCheckParam param, float dt>
class ZeroCheck {
 public:
    // At a rate of 1/dt
    void update(const ZeroCheckInput& in) {
        velocity_ += velocity_alpha * (in.velocity - velocity_);
        if (!in.running) return;
        const float w = velocity_;
        if (w < param.velocity_min && w > -param.velocity_min) return;
        const DQ lost = deadband_dq(param.deadband, in.electrical_position * param.num_poles, in.i_d, in.i_q);
        const float reactance = w * param.num_poles * param.inductance;
        sum_d_ += w * (in.v_d - in.resistance * in.i_d - reactance * in.i_q - in.bus_voltage * lost.d);
        sum_q_ += w * (in.v_q - in.resistance * in.i_q + reactance * in.i_d - in.bus_voltage * lost.q);
        sum_w_ += w * w;
        n_ = n_ + 1;
        if (sum_w_ * dt < param.amount || n_ * dt < param.time) return;
        error = std::atan2(-sum_d_, sum_q_) * (180 / 3.14159265f);
        back_emf = std::sqrt(sum_d_ * sum_d_ + sum_q_ * sum_q_) / sum_w_;
        results = results + 1;
        restart();
    }
    // With another zero from now on
    void reset() {
        restart();
        results = 0;
        error = 0;
    }

    // electrical degrees that the angle in use is ahead of the right one
    volatile float error = 0;
    volatile float back_emf = 0;            // V per rad/s of the shaft
    volatile uint32_t results = 0;

 private:
    static constexpr float velocity_alpha = 2 * 3.14159f * 20 * dt;
    void restart() {
        sum_d_ = sum_q_ = sum_w_ = 0;
        n_ = 0;
    }
    uint32_t n_ = 0;
    float velocity_ = 0, sum_d_ = 0, sum_q_ = 0, sum_w_ = 0;
};
}
