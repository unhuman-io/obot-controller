// The iC-Haus encoders against a register model of them
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
import encoder.ichaus;

static int checks, failures;
#define CHECK(condition) \
    do { \
        checks++; \
        if (!(condition)) { \
            failures++; \
            std::printf("line %d: %s\n", __LINE__, #condition); \
        } \
    } while (0)

// motorlib's, by table (CRC_BiSS_43_30bit in icpz.h)
static const uint8_t table[64] = {
    0x00, 0x03, 0x06, 0x05, 0x0C, 0x0F, 0x0A, 0x09, 0x18, 0x1B, 0x1E, 0x1D, 0x14, 0x17, 0x12, 0x11,
    0x30, 0x33, 0x36, 0x35, 0x3C, 0x3F, 0x3A, 0x39, 0x28, 0x2B, 0x2E, 0x2D, 0x24, 0x27, 0x22, 0x21,
    0x23, 0x20, 0x25, 0x26, 0x2F, 0x2C, 0x29, 0x2A, 0x3B, 0x38, 0x3D, 0x3E, 0x37, 0x34, 0x31, 0x32,
    0x13, 0x10, 0x15, 0x16, 0x1F, 0x1C, 0x19, 0x1A, 0x0B, 0x08, 0x0D, 0x0E, 0x07, 0x04, 0x01, 0x02};
static uint8_t table_crc(uint32_t data) {
    uint8_t index = data >> 24 & 0x3F;
    for (int shift = 18; shift >= 0; shift -= 6) index = (data >> shift & 0x3F) ^ table[index];
    return ~table[index] & 0x3F;
}

static void frame_pz(uint8_t* frame, uint32_t position, bool error = false, bool warning = false) {
    const uint32_t word = (position & 0xFFFFFF) << 2 | (error ? 0 : 2) | (warning ? 0 : 1);
    frame[0] = 0xA6;
    frame[1] = position >> 16;
    frame[2] = position >> 8;
    frame[3] = position;
    frame[4] = (word & 3) << 6 | table_crc(word);
}

// The registers behind the frames
template <IcHausType type>
struct Model {
    static inline uint8_t bank[16][0x40], common[0x40], pending[8];
    static inline int reboots, frames, waited_ms;
    static inline bool there;
    static void reset() {
        std::memset(bank, 0x5A, sizeof(bank));
        std::memset(common, 0, sizeof(common));
        reboots = frames = waited_ms = 0;
        there = true;
    }
    static uint8_t& at(uint8_t address) { return address < 0x40 ? bank[common[0] & 15][address] : common[address - 0x40]; }
    static void transfer(const uint8_t* out, uint8_t* in, int length) {
        frames++;
        if (in != nullptr) std::memset(in, 0xFF, length);
        if (!there) return;
        const bool pz = type == IcHausType::PZ;
        if (out[0] == (pz ? 0xCF : 0xD2)) {
            for (int i = 2; i < length; i++) at(out[1] + i - 2) = out[i];
        } else if (pz && out[0] == 0x81) {
            for (int i = 3; i < length; i++) in[i] = at(out[1] + i - 3);
        } else if (!pz && out[0] == 0x97) {
            for (int i = 0; i < 8; i++) pending[i] = at(out[1] + i);
        } else if (!pz && out[0] == 0xAD) {
            for (int i = 2; i < length; i++) in[i] = pending[i - 2];
        } else if (pz && out[0] == 0xD9 && out[1] == 0x10) {
            reboots++;
            std::memset(bank, 0x5A, sizeof(bank));
        } else {
            CHECK(!"an opcode that the encoder has not");
        }
    }
    static void delay_ms(int ms) { waited_ms += ms; }
};

int main() {
    for (uint32_t word = 0; word < 1u << 26; word += 12347) CHECK(ichaus_crc6(word, 26) == table_crc(word) && ichaus_frame_crc6(word) == table_crc(word));

    uint8_t frame[5];
    {   // iC-PZ: absolute from the first frame, over the end of the turn in both directions
        IcHausPosition<IcHausType::PZ> p;
        frame_pz(frame, 0xFFFF00);
        int32_t count = p.update(frame);
        CHECK(count == -256);
        for (const int step : {512, 100000, 3000000, -3000000, -100000, -512}) {
            frame_pz(frame, (p.last + step) & 0xFFFFFF);
            count += p.update(frame);
        }
        CHECK(count == -256 && p.crc_errors == 0 && p.errors == 0 && p.warnings == 0);
        // every single bit
        for (int bit = 0; bit < 32; bit++) {
            frame_pz(frame, 0x123456);
            frame[1 + bit / 8] ^= 1 << bit % 8;
            const uint32_t last = p.last;
            CHECK(p.update(frame) == 0 && p.last == last);
        }
        CHECK(p.crc_errors == 32 && p.bad_in_a_row == 32);
        const uint32_t errors = p.errors;
        frame_pz(frame, p.last + 5, true, true);
        CHECK(p.update(frame) == 5 && p.errors == errors + 1 && p.bad_in_a_row == 0);
        // an encoder that is not there
        std::memset(frame, 0xFF, sizeof(frame));
        CHECK(p.update(frame) == 0 && p.bad_in_a_row == 1);
        std::memset(frame, 0, sizeof(frame));
        CHECK(p.update(frame) == 0 && p.bad_in_a_row == 2);
    }
    {   // iC-MU: a jump is no movement, unless it stays
        IcHausPosition<IcHausType::MU> p;
        const auto update = [&](uint32_t position) {
            frame[0] = 0xA6;
            frame[1] = position >> 16;
            frame[2] = position >> 8;
            frame[3] = position;
            return p.update(frame);
        };
        CHECK(update(0x400000) == 0x400000);
        CHECK(update(0x400100) == 0x100 && update(0x900000) == 0 && update(0x400200) == 0x100 && p.crc_errors == 1);
        CHECK(update(0x900000) == 0 && update(0x900001) == 0 && update(0x900002) == 0 && update(0x900003) == 0x4FFE03);
        CHECK(p.bad_in_a_row == 0);
        // an encoder that is not there any more: no position, however long
        const uint32_t last = p.last;
        for (const int level : {0x00, 0xFF}) {
            update(last);
            std::memset(frame, level, sizeof(frame));
            for (int i = 0; i < 60; i++) CHECK(p.update(frame) == 0);
            CHECK(p.bad_in_a_row == 60 && p.last == last);
        }
        CHECK(update(last + 3) == 3 && p.bad_in_a_row == 0);
    }
    {
        using IO = Model<IcHausType::PZ>;
        IO::reset();
        CHECK((IcHausRegisters<IcHausType::PZ, IO>::init(IcHausDisk::PZ03S)));
        CHECK(IO::reboots == 1 && IO::waited_ms == 40);
        CHECK(IO::bank[0][0] == 3 && IO::bank[0][3] == 0xEA && IO::bank[0][0xF] == 0 && IO::bank[0][7] == 0x80);
        CHECK(IO::bank[7][0] == 0x13 && IO::bank[7][3] == 0x11 && IO::bank[7][5] == 0xC8 && IO::bank[2][3] == 0xDD);
        CHECK(IO::bank[8][1] == 1 && IO::bank[8][4] == 0x5A);
        IO::there = false;
        CHECK((!IcHausRegisters<IcHausType::PZ, IO>::init()));
    }
    {
        using IO = Model<IcHausType::MU>;
        IO::reset();
        CHECK((IcHausRegisters<IcHausType::MU, IO>::init()) && IO::bank[0][0xE] == 4);
        IO::there = false;
        CHECK((!IcHausRegisters<IcHausType::MU, IO>::init()));
    }
    std::printf("ichaus: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
