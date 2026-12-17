#pragma once
#include <cstdint>
#include <cstring>
#include "../text_api.h"
import calibration;

// The calibration (calibration.cppm) in the text api of a board. The cal_
// variables are the data the firmware works with. Setting one changes that
// and marks it as valid; the flash only changes with a request:
//   cal_save     the variables to the flash
//   cal_load     what is in the flash back into the variables
//   cal_erase    the flash and the variables to none
// each answered with ok or what is wrong. They need the motor off.
// cal_valid says which values have been set (CalibrationData::Valid), and is
// the last one to be written by a host that puts a saved calibration back.

#define CALIBRATION_INT(name, member, bit) \
    text_int(name, [] { return static_cast<int64_t>(member); }, [](int64_t v) { member = v; CALIBRATION_VALID |= CalibrationData::bit; })
#define CALIBRATION_FLOAT(name, member, bit) \
    text_float(name, [] { return static_cast<float>(member); }, [](float v) { member = v; CALIBRATION_VALID |= CalibrationData::bit; })
#define CALIBRATION_VALID calibration_data.valid

// data: the CalibrationData, a variable with the name calibration_data. Store: its CalibrationStore
#define CALIBRATION_TEXT_VARIABLES(data, Store) \
    CALIBRATION_INT("cal_electrical_zero", data.electrical_zero, ELECTRICAL_ZERO), \
        CALIBRATION_INT("cal_position_zero", data.position_zero, POSITION_ZERO), \
        CALIBRATION_FLOAT("cal_ia_bias", data.current_bias[0], CURRENT_BIAS), \
        CALIBRATION_FLOAT("cal_ib_bias", data.current_bias[1], CURRENT_BIAS), \
        CALIBRATION_FLOAT("cal_ic_bias", data.current_bias[2], CURRENT_BIAS), \
        CALIBRATION_FLOAT("cal_ia_gain", data.current_gain[0], CURRENT_GAIN), \
        CALIBRATION_FLOAT("cal_ib_gain", data.current_gain[1], CURRENT_GAIN), \
        CALIBRATION_FLOAT("cal_ic_gain", data.current_gain[2], CURRENT_GAIN), \
        CALIBRATION_INT("cal_encoder_dir", data.encoder_dir, PHASE_ORDER), \
        CALIBRATION_INT("cal_phase_mode", data.phase_mode, PHASE_ORDER), \
        text_int("cal_valid", [] { return static_cast<int64_t>(data.valid); }, [](int64_t v) { data.valid = v; }), text_int("cal_sequence", [] { return static_cast<int64_t>(Store::sequence()); })

// How long one of the three takes at the most, us, and 0 for any other request. A host
// waits 10 ms for an answer if it isn't told so (TIMEOUT_REQUEST in motor_messages.h).
inline uint32_t calibration_request_time_us(const char* request) {
    return std::strcmp(request, "cal_save") == 0 || std::strcmp(request, "cal_erase") == 0 ? 100'000 : 0;
}

// False: the request is none of the three
template <typename Store>
bool calibration_request(const char* request, CalibrationData& data, bool allowed, TextOut& out) {
    const bool save = std::strcmp(request, "cal_save") == 0, load = std::strcmp(request, "cal_load") == 0;
    if (!save && !load && std::strcmp(request, "cal_erase") != 0) return false;
    if (!allowed) {
        out.put("the motor is on");
        return true;
    }
    if (load) {
        out.put(Store::load(data) ? "ok" : "no calibration");
        return true;
    }
    const CalibrationResult result = save ? Store::save(data) : Store::erase();
    if (!save && result == CalibrationResult::OK) data = {};
    out.put(result == CalibrationResult::OK ? "ok" : result == CalibrationResult::FLASH_ERROR ? "flash error"
                                                                                              : "verify error");
    return true;
}
