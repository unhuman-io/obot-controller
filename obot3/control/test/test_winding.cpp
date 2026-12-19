// Host test of control/winding.cppm: a wheel's motor with a deadband, a back emf and a winding that warms up
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <random>
import control.winding;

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

constexpr float dt = 1e-4f;
constexpr WindingParam param = {
    .resistance_25 = .15f,
    .num_poles = 15,
    .deadband = {.current = {.25f, .5f, .75f, 1, 1.5f, 2}, .loss = {.0007f, .0017f, .0028f, .0038f, .0052f, .006f}},
};

struct Motor {
    float temperature = 25, resistance_25 = .15f;
    float angle = 1, velocity = 0, i_q = .2f, bus = 41, zero_error = 0;     // electrical rad of the zero
    float velocity_desired = 0;
    float deadband_scale = 1;                                               // of what the firmware's table has
    float noise = 0;
    std::mt19937 random{1};
    float resistance() const { return resistance_25 * (1 + .00393f * (temperature - 25)); }
    WindingInput measure(float i_d) {
        const float theta = angle * param.num_poles, c = std::cos(theta), s = std::sin(theta);
        const float alpha = c * i_d + s * i_q, beta = -s * i_d + c * i_q, h = std::sqrt(3.f) / 2;
        const auto e = [&](float i) { return deadband_scale * bus * deadband_loss(param.deadband, i); };
        const float ea = e(alpha), eb = e(-alpha / 2 + h * beta), ec = e(-alpha / 2 - h * beta);
        const float e_d = c * (2 * ea - eb - ec) / 3 - s * (eb - ec) / (2 * h);
        std::normal_distribution<float> n(0, 1);
        const float v = resistance() * i_d + e_d + .44f * velocity * std::sin(zero_error);
        angle += velocity * dt;
        return {.i_d = i_d + noise * .03f * n(random), .i_q = i_q + noise * .03f * n(random), .v_d = v + noise * .05f * n(random), .electrical_position = angle, .velocity = velocity + noise * .5f * n(random), .velocity_desired = velocity_desired, .bus_voltage = bus, .controlled = true};
    }
};

using Winding = WindingTemperature<param, dt>;

// until the next probe has ended: the largest d current on the way
static float probe(Winding& w, Motor& m, float seconds = 2) {
    w.probe_request = true;
    w.result = Winding::NONE;
    float i_d = 0, largest = 0;
    for (int i = 0; i < seconds / dt && w.result == Winding::NONE; i++) {
        const float last = i_d;
        i_d = w.update(m.measure(i_d));
        largest = std::fmax(largest, i_d);
        if (w.result == Winding::NONE) CHECK(std::fabs(i_d - last) < .02f, "a step of the probe's current, %g", i_d - last);
    }
    return largest;
}

int main() {
    // the deadband's table
    CHECK(deadband_loss(param.deadband, 0) == 0, "at 0");
    CHECK(std::fabs(deadband_loss(param.deadband, .375f) - .0012f) < 1e-6f, "between two points %g", deadband_loss(param.deadband, .375f));
    CHECK(deadband_loss(param.deadband, 9) == .006f && deadband_loss(param.deadband, -9) == -.006f, "beyond the last");
    for (float i = -3; i < 3; i += .01f) CHECK(std::fabs(deadband_loss(param.deadband, i + .01f) - deadband_loss(param.deadband, i)) < 5e-5f, "no jump at %g", i);

    // temperatures, angles, speeds and a zero that is 10 degrees off, with noise
    float worst = 0;
    for (const float temperature : {0.f, 25.f, 80.f, 130.f}) {
        for (int n = 0; n < 12; n++) {
            Winding w;
            Motor m;
            m.temperature = temperature;
            m.angle = n * .035f;
            m.velocity = m.velocity_desired = n % 3 - 1;
            m.zero_error = .17f;
            m.noise = 1;
            const float largest = probe(w, m);
            CHECK(w.result == Winding::OK && w.probes == 1 && std::fabs(largest - 5) < 1e-3f, "result %d, largest current %g", w.result, largest);
            worst = std::fmax(worst, std::fabs(w.temperature_of(w.resistance) - temperature));
        }
    }
    CHECK(worst < 3, "a probe is %g deg C off", worst);
    std::printf("a probe: %.1f deg C off at the most\n", worst);
    // the table 15 % wrong
    worst = 0;
    for (int n = 0; n < 24; n++) {
        Winding w;
        Motor m;
        m.angle = n * .0175f;
        m.deadband_scale = 1.15f;
        probe(w, m);
        worst = std::fmax(worst, std::fabs(w.temperature_of(w.resistance) - 25));
    }
    CHECK(worst < 8, "with a wrong deadband %g deg C off", worst);
    std::printf("with a deadband 15 %% off: %.1f deg C off at the most\n", worst);

    // a board with another resistance, calibrated at 20 deg C
    {
        Winding w;
        Motor m;
        m.resistance_25 = .17f;
        m.temperature = 20;
        CHECK(!w.calibrate(20), "there is no probe yet");
        probe(w, m);
        CHECK(w.calibrate(20) && std::fabs(w.resistance_25 - .17f) < .002f && w.temperature == 20, "calibrated: %g", w.resistance_25);
        m.temperature = 90;
        for (int n = 0; n < 4; n++) probe(w, m);
        CHECK(std::fabs(w.temperature_of(w.resistance) - 90) < 3, "then at 90: %g", w.temperature_of(w.resistance));
    }
    // the thermal model: 5 A for 10 minutes against the same with steps of a second, and probes that correct a wrong model
    {
        Winding w;
        w.probe_period = 0;
        Motor m;
        m.i_q = 5;
        for (int i = 0; i < 600 / dt; i++) w.update({.i_q = 5, .controlled = true});
        double t = 25;
        for (int i = 0; i < 600; i++) t += (1.5 * .15 * (1 + .00393 * (t - 25)) * 25 - (t - 25) / 3) / 150;
        CHECK(std::fabs(w.temperature - t) < .3, "5 A for 600 s: %g against %g", static_cast<double>(w.temperature), t);
        CHECK(w.deviation() > 10, "it is less sure of it: %g", w.deviation());
        std::printf("5 A for 600 s: %.1f deg C\n", static_cast<double>(w.temperature));
        m.i_q = .2f;
        m.temperature = 60;
        for (int n = 0; n < 5; n++) probe(w, m);
        CHECK(std::fabs(w.temperature - 60) < 2.5f && w.deviation() < 2, "probes correct it: %g +- %g", static_cast<double>(w.temperature), w.deviation());
    }
    // by itself: the first after a second, then every minute, and never with the motor off, or while it moves
    {
        Winding w;
        Motor m;
        float i_d = 0;
        const auto run = [&](float seconds, bool controlled = true) {
            float largest = 0;
            for (int i = 0; i < seconds / dt; i++) {
                WindingInput in = m.measure(i_d);
                in.controlled = controlled;
                i_d = w.update(in);
                largest = std::fmax(largest, i_d);
            }
            return largest;
        };
        CHECK(run(5, false) == 0 && w.probes == 0, "none with the motor off");
        run(5);
        CHECK(w.probes == 1, "%u probes in the first 5 s", static_cast<unsigned>(w.probes));
        run(130);
        CHECK(w.probes == 3, "%u probes after 135 s", static_cast<unsigned>(w.probes));
        m.velocity = m.velocity_desired = 5;
        CHECK(run(130) == 0 && w.probes == 3, "none while it turns fast");
        m.velocity = m.velocity_desired = 0;
        run(1);
        CHECK(w.probes == 4, "and then at once: %u", static_cast<unsigned>(w.probes));
        // switched off in the middle of one
        w.probe_request = true;
        CHECK(run(.2f) > 2, "in a probe");
        CHECK(run(.1f, false) == 0 && w.result == Winding::STOPPED && w.probes == 4, "stopped: %d", w.result);
        // asked for with the motor off: not kept for later
        w.result = Winding::NONE;
        w.probe_request = true;
        run(.1f, false);
        CHECK(!w.probe_request && w.result == Winding::STOPPED, "a request with the motor off: %d", w.result);
        CHECK(run(1) == 0, "and no probe then");
        // pushed in the middle of one
        w.probe_request = true;
        run(.2f);
        m.i_q = 4;
        run(1);
        CHECK(w.result == Winding::MOVED && w.probes == 4, "pushed: %d", w.result);
        m.i_q = .2f;
        // the d current turns the motor: off within 20 ms
        w.result = Winding::NONE;
        w.probe_request = true;
        run(.4f);
        CHECK(i_d > 2, "in a probe: %g", i_d);
        m.velocity = 2;
        run(.02f);
        CHECK(i_d == 0 && w.result == Winding::MOVED && w.probes == 4, "it turns: %g A, %d", i_d, w.result);
        m.velocity = 0;
        run(.5f);
        // an open phase
        m.resistance_25 = 2;
        w.probe_request = true;
        const float before = w.temperature;
        run(1);
        CHECK(w.result == Winding::IMPLAUSIBLE && std::fabs(w.temperature - before) < 1, "implausible: %d", w.result);
    }
    // while something is recorded: none by itself, but one that is asked for
    {
        Winding w;
        Motor m;
        float i_d = 0;
        bool automatic = false;
        const auto run = [&](float seconds) {
            float largest = 0;
            for (int i = 0; i < seconds / dt; i++) {
                WindingInput in = m.measure(i_d);
                in.automatic = automatic;
                i_d = w.update(in);
                largest = std::fmax(largest, i_d);
            }
            return largest;
        };
        CHECK(run(5) == 0 && w.probes == 0, "none by itself");
        w.probe_request = true;
        run(1);
        CHECK(w.probes == 1, "one that is asked for");
        automatic = true;
        run(59.8f);
        CHECK(i_d > 2, "in the next one: %g", i_d);
        automatic = false;
        run(2 * dt);
        CHECK(i_d == 0 && w.result == Winding::STOPPED && w.probes == 1, "which ends: %g A, %d", i_d, w.result);
    }
    // calibrated in the middle of the model's sums: nothing of the time before comes on top
    {
        Winding w;
        w.probe_period = 0;
        Motor m;
        probe(w, m);
        for (int i = 0; i < 995; i++) w.update({.i_q = 100, .controlled = true});
        CHECK(w.calibrate(25) && w.temperature == 25, "calibrated");
        for (int i = 0; i < 1000; i++) w.update({.controlled = true});
        CHECK(std::fabs(w.temperature - 25) < .01f, "and it stays: %g", static_cast<double>(w.temperature));
    }
    // the current's limit goes down with the temperature, and to 0 for one that is none
    {
        constexpr WindingParam limited = [] {
            WindingParam p = param;
            p.current_limit = 8;
            return p;
        }();
        WindingTemperature<limited, dt> w;
        CHECK(w.current_limit() == 8, "at the start %g", w.current_limit());
        w.resistance = .15f;
        w.probes = 1;
        CHECK(w.calibrate(25), "calibrated");
        float last = 8;
        for (float t = 20; t < 100; t += .5f) {
            w.temperature = t;
            const float limit = w.current_limit();
            CHECK(limit <= last && limit >= 3 && last - limit < .21f, "at %g deg C: %g after %g", t, limit, last);
            if (t <= 67) CHECK(limit == 8, "at %g deg C: %g", t, limit);
            if (t >= 87) CHECK(limit == 3, "at %g deg C: %g", t, limit);
            last = limit;
        }
        w.temperature = 77;
        CHECK(std::fabs(w.current_limit() - 5.5f) < 1e-3f, "in the middle: %g", w.current_limit());
        w.temperature = NAN;
        CHECK(w.current_limit() == 3, "no temperature, but it holds: %g", w.current_limit());
        w.temperature = 30;
        CHECK(w.current_limit(80) == 8 && std::fabs(w.current_limit(95) - 5.5f) < 1e-3f && w.current_limit(120) == 3 && w.current_limit(NAN) == 3, "the board's: %g %g %g", w.current_limit(80), w.current_limit(95), w.current_limit(120));
        // 8 A all the time: never above temperature_off, in the model
        WindingTemperature<limited, dt> hot;
        hot.probe_period = 0;
        for (int i = 0; i < 3600 * 100; i++) {
            for (int k = 0; k < 10; k++) hot.update({.i_q = hot.current_limit(), .controlled = true});
        }
        CHECK(hot.temperature < 90 && hot.temperature > 40, "an hour or so at the limit: %g", static_cast<double>(hot.temperature));
        std::printf("at the limit for 6 minutes: %.1f deg C, %.1f A\n", static_cast<double>(hot.temperature), hot.current_limit());
    }
    std::printf("winding: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
