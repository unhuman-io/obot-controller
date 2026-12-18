module;
#include <cstddef>
#include <cstdint>
#include <initializer_list>

export module encoder.ichaus;

export {
// The iC-Haus encoders iC-PZ (optical) and iC-MU (magnetic) as motor
// encoders, after motorlib/sensors/encoders/icpz.h and icmu.h: the position
// frame that the fast loop reads, and the registers that are set at the
// start. What calibrates the encoder itself, and is kept in its own memory,
// is left to the obot_g474 firmware.
//
// Both give a 24 bit absolute angle, which is known from the first frame on.

enum class IcHausType : uint8_t { PZ,
                                  MU };
enum class IcHausDisk : uint8_t { DEFAULT,
                                  PZ03S };     // what an iC-PZ looks at, where its own memory doesn't say it

// The checksum of an iC-PZ frame: CRC-6 x^6 + x + 1 of the 26 bits before it, inverted
constexpr uint8_t ichaus_crc6(uint32_t data, int bits) {
    uint8_t crc = 0;
    for (int i = bits - 1; i >= 0; i--) {
        const bool in = (data >> i & 1) != 0, out = (crc & 0x20) != 0;
        crc = crc << 1 & 0x3F;
        if (in != out) crc ^= 0x03;
    }
    return ~crc & 0x3F;
}
// The same for the 26 bits of a frame, a byte at a time: it is in every pass of the
// fast loop, where the 26 steps took 300 cycles of the 3400
struct IcHausCRCTable {
    uint8_t next[256];              // by the checksum so far, shifted to the top, with the next byte
    consteval IcHausCRCTable() :
        next{} {
        for (int i = 0; i < 256; i++) next[i] = ~ichaus_crc6(i, 8) & 0x3F;
    }
};
inline constexpr IcHausCRCTable ichaus_crc_table{};
constexpr uint8_t ichaus_frame_crc6(uint32_t data) {
    const auto& next = ichaus_crc_table.next;
    uint8_t crc = next[data >> 24 & 0x03];
    crc = next[(crc << 2 ^ data >> 16) & 0xFF];
    crc = next[(crc << 2 ^ data >> 8) & 0xFF];
    crc = next[(crc << 2 ^ data) & 0xFF];
    return ~crc & 0x3F;
}

// Counts from the frames. What is wrong with a frame is counted, and the
// position stays for it.
template <IcHausType type>
class IcHausPosition {
 public:
    static constexpr int32_t cpr = 1 << 24;
    static constexpr int frame_length = type == IcHausType::PZ ? 5 : 4;    // the opcode, the position, and the iC-PZ's status and checksum
    static constexpr uint8_t opcode = 0xA6;

    // The way since the last good frame, and for the first one from 0: the position is absolute
    int32_t update(const uint8_t* frame) {
        const uint32_t position = static_cast<uint32_t>(frame[1]) << 16 | frame[2] << 8 | frame[3];
        raw = position;
        // Both send the opcode back ahead of the position. Without it nothing is there: a
        // wire is open, or the encoder has no supply
        bool good = frame[0] == opcode;
        if constexpr (type == IcHausType::PZ) {
            // error and warning, both active low, and the checksum
            if (!(frame[4] & 0x80)) errors = errors + 1;
            if (!(frame[4] & 0x40)) warnings = warnings + 1;
            good &= ichaus_frame_crc6(position << 2 | frame[4] >> 6) == (frame[4] & 0x3F);
        }
        int32_t difference = static_cast<int32_t>((position - last) << 8) >> 8;
        if constexpr (type == IcHausType::MU) {
            // No checksum. What can be told is a position that the rotor cannot
            // have reached: 1/64 turn between two samples. Three in a row are real.
            constexpr int32_t step_max = 1 << 18;
            if (!good) {
                // not one of the three
            } else if (started && (difference > step_max || difference < -step_max) && rejected < 3) {
                rejected++;
                good = false;
            } else {
                rejected = 0;
            }
        }
        if (!good) {
            crc_errors = crc_errors + 1;
            bad_in_a_row = bad_in_a_row + 1;
            return 0;
        }
        bad_in_a_row = 0;
        started = true;
        last = position;
        return difference;
    }

    uint32_t last = 0;
    uint8_t rejected = 0;
    bool started = false;           // there has been a good frame
    volatile uint32_t raw = 0, errors = 0, warnings = 0, crc_errors = 0, bad_in_a_row = 0;
};

// The registers. IO, static functions:
//   transfer(out, in, length)      one frame, waited for. in may be nullptr.
//   delay_ms(ms)                   with the watchdog fed
template <IcHausType type, typename IO>
struct IcHausRegisters {
    static constexpr uint8_t bank_address = 0x40;

    static void write(uint8_t address, const uint8_t* data, int length) {
        uint8_t out[2 + 8] = {type == IcHausType::PZ ? uint8_t{0xCF} : uint8_t{0xD2}, address};
        for (int i = 0; i < length; i++) out[2 + i] = data[i];
        IO::transfer(out, nullptr, 2 + length);
    }
    static void read(uint8_t address, uint8_t* data, int length) {
        uint8_t out[3 + 8] = {type == IcHausType::PZ ? uint8_t{0x81} : uint8_t{0x97}, address}, in[3 + 8];
        if constexpr (type == IcHausType::PZ) {
            IO::transfer(out, in, 3 + length);
            for (int i = 0; i < length; i++) data[i] = in[3 + i];
        } else {
            // the request, and then its result
            IO::transfer(out, nullptr, 2);
            out[0] = 0xAD;
            out[1] = 0;
            IO::transfer(out, in, 2 + length);
            for (int i = 0; i < length; i++) data[i] = in[2 + i];
        }
    }
    // Written and read back. The addresses below 0x40 are the bank's.
    static bool set(uint8_t bank, uint8_t address, std::initializer_list<uint8_t> values) {
        write(bank_address, &bank, 1);
        write(address, values.begin(), values.size());
        uint8_t back[8] = {};
        read(address, back, values.size());
        int i = 0;
        for (const uint8_t value : values) {
            if (back[i++] != value) return false;
        }
        return true;
    }
    // False if the encoder is not there or doesn't take a setting. 50 ms for an iC-PZ.
    static bool init(IcHausDisk disk = IcHausDisk::DEFAULT) {
        if constexpr (type == IcHausType::MU) {
            return set(0, 0x0E, {4});                       // filter 4
        } else {
            set(0, 0, {3});                                 // fast speed on port a, first
            const uint8_t reboot[] = {0xD9, 0x10};
            IO::transfer(reboot, nullptr, sizeof(reboot));
            IO::delay_ms(40);                               // it doesn't say when it is done
            bool ok = set(0, 0, {3});
            ok &= set(7, 0x9, {0});                         // no multi turn data
            ok &= set(7, 0xA, {0});
            ok &= set(7, 0x0, {0x13, 0x07, 0, 0x11});       // the absolute track's check is no error
            ok &= set(7, 0x4, {0x0C, 0xC8, 0, 0x02});       // but a warning
            ok &= set(0, 0xF, {0});                         // and corrects no position after the first
            ok &= set(2, 0x3, {0xDD});                      // fast dynamic digital calibration
            ok &= set(2, 0x0, {0, 0});                      // no dynamic analog calibration
            ok &= set(0, 0x3, {0xEA});                      // interpolator filter of the datasheet
            if (disk == IcHausDisk::PZ03S) {
                ok &= set(8, 0x0, {0, 1});
                ok &= set(8, 0x2, {0, 0});
                ok &= set(0, 0x7, {8 << 4});
            }
            return ok;
        }
    }
};
}
