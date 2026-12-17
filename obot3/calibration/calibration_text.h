#pragma once
#include <cstdint>
#include <cstring>
#include "../text_api.h"
import calibration;

// The calibration (calibration.cppm) in the text api of a board: the requests
//   cal_save     what the firmware works with to the flash
//   cal_load     what is in the flash back
//   cal_erase    the flash and what the firmware works with to none
// each answered with ok or what is wrong. They need the motor off. The values
// are variables of the project's, with names that start with cal_.

// How long one of the three takes at the most, us, and 0 for any other request. A host
// waits 10 ms for an answer if it isn't told so (TIMEOUT_REQUEST in motor_messages.h).
inline uint32_t calibration_request_time_us(const char* request) {
    return std::strcmp(request, "cal_save") == 0 || std::strcmp(request, "cal_erase") == 0 ? 100'000 : 0;
}

// False: the request is none of the three
template <typename Store, typename Data>
bool calibration_request(const char* request, Data& data, bool allowed, TextOut& out) {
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
