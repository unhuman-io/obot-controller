// Host test of control/zero_check.cppm: a turning motor with a deadband and a zero that is off
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <random>
import control.zero_check;

static int checks, failures;
#define CHECK(x, ...) \
    do { \
        checks++; \
        if (!(x)) { \
            failures++; \
            std::printf("line %d: %s: ", __LINE__, #x); \
            std::printf(__VA_ARGS__); \
            std::printf("\n"); \
        } \
    } while (0)

constexpr float dt = 1e-3f;
constexpr ZeroCheckParam param = {
    .inductance = .5e-3f,
    .num_poles = 15,
    .deadband = {.current = {.25f, .5f, .75f, 1, 1.5f, 2}, .loss = {.0007f, .0017f, .0028f, .0038f, .0052f, .006f}},
};
using Check = ZeroCheck<param, dt>;

struct Motor {
    float ahead = 0;                // electrical deg that the angle in use is ahead
    float i_q = .3f, i_d = 0, offset = 0, noise = 1;
    float angle = 0;                // of the shaft, the right one
    std::mt19937 random{1};
    // From the phases: the voltages that the controller needs for the currents in its own frame
    ZeroCheckInput at(float velocity) {
        angle += velocity * dt;
        const double used = angle * 15 + ahead * M_PI / 180, right = angle * 15, w = velocity * 15, R = .16, L = .5e-3, flux = .44 / 15;
        const double c = std::cos(used), s = std::sin(used), iq = velocity > 0 ? i_q : -i_q;
        const double i_alpha = c * i_d + s * iq, i_beta = -s * i_d + c * iq;
        // the currents' angle goes with -used, and the magnets' voltage is w * flux on the right q axis
        const double e_alpha = w * flux * std::sin(right), e_beta = w * flux * std::cos(right);
        const double v_alpha = R * i_alpha + L * w * i_beta + e_alpha, v_beta = R * i_beta - L * w * i_alpha + e_beta;
        const DQ lost = deadband_dq(param.deadband, used, i_d, iq);
        std::normal_distribution<double> n(0, 1);
        return {.i_d = float(i_d + noise * .03 * n(random)), .i_q = float(iq + noise * .03 * n(random)), .v_d = float(c * v_alpha - s * v_beta + 41 * lost.d + offset + noise * .05 * n(random)), .v_q = float(s * v_alpha + c * v_beta + 41 * lost.q + noise * .05 * n(random)), .electrical_position = float(used / 15), .velocity = float(velocity + noise * .6 * n(random)), .bus_voltage = 41, .resistance = .16f, .running = true};
    }
};

int main() {
    float worst = 0;
    for (const float ahead : {-60.f, -13.8f, 0.f, 5.2f, 90.f, 170.f}) {
        for (const float velocity : {.8f, -2.f, 6.f}) {
            Check check;
            Motor m;
            m.ahead = ahead;
            for (int i = 0; i < 30000; i++) check.update(m.at(velocity));
            worst = std::fmax(worst, std::fabs(check.error - ahead));
            CHECK(check.results > 0 && std::fabs(check.error - ahead) < 1.5f, "%g rad/s: %g instead of %g", velocity, double(check.error), ahead);
            CHECK(std::fabs(check.back_emf - .44f) < .02f, "back emf %g", double(check.back_emf));
        }
    }
    std::printf("the zero's error: %.2f electrical deg off at the most\n", worst);
    // current on both axes
    {
        Check check;
        Motor m;
        m.ahead = 3;
        m.i_q = 5;
        m.i_d = 5;
        for (int i = 0; i < 20000; i++) check.update(m.at(2));
        CHECK(std::fabs(check.error - 3) < 1.5f, "with 5 A: %g", double(check.error));
    }
    // an offset of the voltage goes out with the way back, which one way alone would not do
    {
        Check one, both;
        Motor m, n;
        m.offset = n.offset = .05f;
        for (int i = 0; i < 3500; i++) one.update(m.at(2));
        for (int i = 0; i < 3500; i++) both.update(n.at(i / 250 % 2 ? 2 : -2));
        CHECK(one.results == 1 && std::fabs(one.error) > 2, "one way: %g", double(one.error));
        CHECK(both.results == 1 && std::fabs(both.error) < 1, "both ways: %g", double(both.error));
    }
    // nothing from a motor that stands, creeps or is off, and a new beginning
    {
        Check check;
        Motor m;
        for (int i = 0; i < 60000; i++) check.update(m.at(i % 2 ? 0 : .1f));
        CHECK(check.results == 0, "standing still");
        for (int i = 0; i < 5000; i++) {
            ZeroCheckInput in = m.at(6);
            in.running = false;
            check.update(in);
        }
        CHECK(check.results == 0, "off");
        for (int i = 0; i < 5000; i++) check.update(m.at(6));
        CHECK(check.results > 0, "and on");
        check.reset();
        CHECK(check.results == 0 && check.error == 0, "reset");
    }
    std::printf("zero check: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
